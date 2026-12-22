#pragma once

#include "AudioEngine.h"
#include "PluginManager.h"
#include "Timecode.h"
#include "ControlRouter.h"
#include "Automation.h"
#include "AudioPlayer.h"
#include "Multitrack.h"
#include "RemoteServer.h"

namespace bal
{
    struct Snapshot
    {
        int id = nextObjectId();
        juce::String name;
        juce::ValueTree data;            // RACKS > RACK > SLOT (réglages + états des plugins)
        bool recallPluginStates = true;  // sinon : seulement bypass/mute/solo/gains/mix
        juce::String notes;
    };

    /** Modèle central : moteurs audio, racks, snapshots, contrôle, timecode, automation. */
    class Session : public juce::ChangeBroadcaster,
                    private juce::Timer
    {
    public:
        enum class ChangeSource { ui, controller, automation, snapshot };

        explicit Session (PluginManager& pm);
        ~Session() override;

        PluginManager& pluginManager;
        TimecodeManager timecode;
        std::unique_ptr<ControlRouter> control;
        std::unique_ptr<AutomationPlayer> automation;
        std::unique_ptr<AudioPlayer> player;
        std::unique_ptr<MultitrackRecorder> multitrack;
        /** Télécommande web (téléphone / tablette), arrêtée par défaut. */
        std::unique_ptr<RemoteServer> remote;
        std::shared_ptr<int> aliveToken = std::make_shared<int> (0);

        //======================================================================
        // Moteurs audio
        AudioEngine* addEngine (const juce::String& name, const juce::XmlElement* deviceState = nullptr, int id = 0);
        void removeEngine (int engineId);
        AudioEngine* findEngine (int engineId) const;
        /** Comme findEngine mais sans repli sur le premier moteur. */
        AudioEngine* findEngineExact (int engineId) const;

        /** Choisit le moteur qui fournit les entrées d'un rack (synchronisation automatique par pont d'horloge). */
        void setRackInputEngine (int rackId, int inputEngineId);
        /** Reconstruit les ponts d'horloge entre moteurs (appelé automatiquement si la config change). */
        void rebuildBridges();
        /** Un moteur dont l'entrée et la sortie sont deux périphériques différents (horloges non synchronisées) ? */
        bool engineHasSplitDevices (int engineId) const;
        /** Sépare un tel moteur en deux moteurs (entrée / sortie) reliés par un pont d'horloge. */
        bool splitEngineDevices (int engineId, juce::String& message);
        std::vector<AudioEngine*> getEngines() const;

        // Racks (ordre d'affichage global)
        std::shared_ptr<Rack> addRack (int engineId, const juce::String& name, int channels);
        void addExistingRack (std::shared_ptr<Rack> rack);
        void removeRack (int rackId);
        void moveRack (int rackId, int newIndex);
        std::vector<std::shared_ptr<Rack>> getAllRacksOrdered() const;
        std::shared_ptr<Rack> findRack (int rackId) const;
        std::shared_ptr<Rack> getRackAtPosition (int index) const;
        std::shared_ptr<PluginSlot> findSlot (int slotId, std::shared_ptr<Rack>* rackOut = nullptr) const;

        //======================================================================
        // Presets (.balrack) : un rack entier ou une suite de plugins, avec tous leurs réglages
        static juce::File getPresetFolder();
        static juce::Array<juce::File> listPresets();
        bool saveRackPreset (const Rack& rack, const juce::File& file);
        bool saveChainPreset (const Rack& rack, const std::vector<int>& slotIds, const juce::File& file);
        /** Crée un rack (muté) depuis un preset. */
        std::shared_ptr<Rack> addRackFromPreset (const juce::File& file, int engineId, juce::StringArray& errors);
        /** Insère les plugins d'un preset (rack ou chaîne) dans un rack existant, à la position donnée. */
        int insertChainPreset (int rackId, int index, const juce::File& file, juce::StringArray& errors);
        /** Fichier audio d'une session déplacée : tel quel s'il existe, sinon chemin relatif, puis à côté de la
            session, puis dans son dossier « Audio ». Inchangé si rien n'est trouvé. */
        static juce::File relocate (const juce::File& f, const juce::String& relativePath, const juce::File& baseDir);
        static bool isPresetFile (const juce::File& f) { return f.hasFileExtension ("balrack"); }

        /** Insère un plugin dans un rack (bloquant le temps du chargement). */
        std::shared_ptr<PluginSlot> insertPlugin (int rackId, int index, const juce::PluginDescription& desc,
                                                  bool sandbox, juce::String& error);
        void removePlugin (int rackId, int slotId);
        /** Change le mode sandbox / canaux d'un slot (rechargement avec conservation d'état). */
        bool reloadSlot (int rackId, int slotId, bool sandbox, PluginSlot::ChannelMode mode, juce::String& error);

        //======================================================================
        // Cibles de contrôle (thread-safe)
        void setTargetValue (const ControlTarget& t, float normalised, ChangeSource source);
        float getTargetValue (const ControlTarget& t) const;
        juce::String describeTarget (const ControlTarget& t) const;
        bool wasTouchedRecently (const ControlTarget& t) const;
        /** Valeur lisible d'une cible pour une valeur normalisée (« -6.0 dB », « 2.50 kHz », « ON »…). */
        juce::String describeValue (const ControlTarget& t, float normalised) const;
        /** Dernier paramètre touché dans l'éditeur d'un plugin (cible valide ou type none). */
        ControlTarget getLastTouchedTarget() const { return lastTouchedTarget; }
        /** Remplacement d'un plugin : ses pistes d'automation suivent, paramètres retrouvés par leur nom. */
        void retargetAutomation (const PluginSlot& oldSlot, const PluginSlot& newSlot);
        void pollEditorMovements();

        //======================================================================
        // Snapshots
        std::vector<Snapshot> snapshots;
        int currentSnapshot = -1;
        Snapshot captureSnapshot (const juce::String& name, bool includePluginStates = true);
        void storeSnapshot (const juce::String& name);
        void updateSnapshot (int index);
        void recallSnapshot (int index);
        void recallSnapshotById (int snapshotId);
        void deleteSnapshot (int index);
        /** Échange deux snapshots voisins de la liste (le snapshot courant et les commandes liées suivent). */
        void moveSnapshot (int from, int to);
        int findSnapshotByName (const juce::String& name) const;
        int indexOfSnapshotId (int id) const;

        //======================================================================
        // Fichiers
        juce::ValueTree toValueTree() const;
        bool saveToFile (const juce::File& f);
        bool loadFromFile (const juce::File& f, juce::StringArray& errors);
        bool loadFromValueTree (const juce::ValueTree& v, juce::StringArray& errors);
        void newSession();
        juce::File currentFile;
        std::atomic<bool> dirty { false };
        void markDirty() { dirty.store (true); editGeneration.fetch_add (1); }

        //======================================================================
        /** Annuler / rétablir (Ctrl+Z / Ctrl+Maj+Z). Couvre les racks, plugins (y compris leurs réglages
            internes), cues, pads, snapshots et automation. Ne touche jamais aux MUTE (sécurité larsen),
            ni aux cartes son. Restauration sans recharger les plugins quand la chaîne n'a pas changé. */
        bool canUndo() const                    { return undoPos > 0 || undoPending; }
        bool canRedo() const                    { return undoPos + 1 < (int) undoStates.size() && ! undoPending; }
        bool undo();
        bool redo();
        void resetUndoHistory();
        /** Enregistre tout de suite l'état courant dans l'historique (sinon : 0,5 s après la dernière modif). */
        void flushUndoCheckpoint();
        /** Vrai si la dernière annulation a remplacé des racks (l'interface doit se recâbler). */
        bool lastUndoRebuiltRacks = false;
        static juce::File getAutosaveFile();
        static juce::File getAutosavePreviousFile();
        static inline juce::File autosaveDirOverride;   // tests : ne pas toucher à la vraie sauvegarde

        /** Sauvegarde automatique : écrit l'état complet (réglages des plugins, cues, vue) dans autosave.bal,
            de façon atomique, en gardant la version précédente (autosave-precedente.bal).
            N'écrase jamais le fichier de la session. Ne réécrit pas si rien n'a changé (sauf force). */
        bool autosaveNow (bool force = false);

        /** Reprend une sauvegarde automatique telle quelle : fichier d'origine, état « modifiée », vue.
            info reçoit un message lisible (heure de la sauvegarde). */
        bool restoreAutosave (const juce::File& f, juce::StringArray& errors, juce::String& info);

        /** État de l'interface (onglet, rack affiché, lecteur détaché…) gardé avec la session. */
        juce::ValueTree uiState { "UISTATE" };

        /** Messages d'état affichés dans l'UI (crash plugin, etc.). */
        juce::StringArray consumeNotifications();

        /** Alertes des moteurs audio (vide si tout va bien). */
        struct EngineAlert
        {
            int engineId; juce::String engineName; AudioEngine::Health state; juce::String message; bool canSplit = false;
            enum class Kind { health, preparation, missingChannels } kind = Kind::health;
        };
        /** Canaux physiques utilisés (racks, cues, pads) -> qui les utilise. */
        std::map<int, juce::StringArray> getChannelUse (int engineId, bool outputs) const;
        /** Noms des canaux à proposer dans les menus : ceux de la carte + ceux de la carte prévue / utilisés
            par le routage, marqués « (prévue) » sans carte ou « (absente) » s'ils manquent. */
        juce::StringArray getPlannedChannelNames (const AudioEngine& e, bool outputs) const;
        /** Canaux utilisés par le routage mais absents de la carte ouverte (« Out 5 », « In 3 »…). */
        juce::StringArray getMissingChannels (const AudioEngine& e, juce::StringArray* users = nullptr) const;
        std::vector<EngineAlert> getEngineAlerts() const;
        void notify (const juce::String& message);
        /** PANIC : coupe tous les sons (lecteur, multipiste) et vide les queues de réverb / delay des racks. */
        void panic();

        /** Mode LIVE : verrouille les éditeurs de plugins (fenêtres locales et sandbox). */
        void setEditorsLocked (bool locked);

    private:
        void timerCallback() override;
        void applySnapshotData (const Snapshot& s);
        void wireTimecode();

        std::vector<std::unique_ptr<AudioEngine>> engines;
        mutable juce::CriticalSection racksLock;
        std::vector<std::shared_ptr<Rack>> racks;

        mutable juce::CriticalSection touchLock;
        std::map<juce::String, double> touchTimes;

        juce::CriticalSection notifLock;
        juce::StringArray notifications;
        std::map<int, int> lastCrashCounts;
        int autosaveCounter = 0, healthCounter = 0, autosaveSoon = -1;
        bool lastDirtySeen = false;
        juce::String lastUiStateSeen, lastMissingSig;
        // historique d'annulation : undoStates[undoPos] = état courant
        std::vector<juce::String> undoStates;
        int undoPos = -1;
        std::atomic<juce::uint32> editGeneration { 0 };
        juce::uint32 undoGenSeen = 0;
        double undoLastEditMs = 0.0;
        bool undoPending = false;
        juce::String captureUndoState() const;
        void applyUndoState (const juce::ValueTree& from, const juce::ValueTree& to);
        void loadSnapshotsFrom (const juce::ValueTree& v);
        std::vector<int> snapshotIds() const;
        void resetInvalidPlugins();
        std::map<int, double> lastInvalidReset;
        void detachRack (int rackId);
        juce::int64 lastAutosaveHash = 0;
        ControlTarget lastTouchedTarget;
        std::map<const void*, juce::uint32> sandboxTouchCounters;
        class EditorPoller;
        std::unique_ptr<EditorPoller> editorPoller;
        juce::String bridgeSignature;
        juce::String computeBridgeSignature() const;
        std::map<int, AudioEngine::Health> lastEngineHealth;
    };
}
