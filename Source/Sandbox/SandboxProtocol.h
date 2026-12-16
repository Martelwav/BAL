#pragma once

#include "../BalCommon.h"

/*  Protocole hôte <-> process sandbox.

    - Contrôle (chargement, état, éditeur, scan) : messages ValueTree via ChildProcessCoordinator/Worker
      (pipe nommé géré par JUCE).
    - Audio : bloc de mémoire partagée (fichier mappé) + sémaphore nommé pour réveiller le worker.
      L'hôte écrit l'audio, incrémente requestSeq, poste le sémaphore puis attend que responseSeq
      rattrape requestSeq, au plus pendant une fraction de la durée du bloc. En cas de dépassement,
      le bloc passe en sec (bypass) et le buffer n'est pas réécrit tant que le worker n'a pas fini :
      aucune corruption possible.  */

namespace bal::sandbox
{
    constexpr const char* commandLineUID = "bal-sandbox-7f3c";
    constexpr juce::uint32 magic = 0xBA15A0D0;
    constexpr int maxParams = 4096;
    constexpr int maxParamEvents = 512;
    constexpr int maxMidiEvents = 256;

    struct ParamEvent { juce::int32 index; float value; };
    struct MidiEvent  { juce::int32 sampleOffset; juce::int32 size; juce::uint8 data[4]; };

    enum ResponseFlags : juce::int32 { processed = 1, notReady = 2 };

    struct SharedBlock
    {
        juce::uint32 magicNumber;
        std::atomic<juce::uint32> requestSeq;
        std::atomic<juce::uint32> responseSeq;
        std::atomic<juce::int32>  responseFlags;
        std::atomic<juce::int32>  numSamples;
        std::atomic<juce::int32>  numChannels;
        std::atomic<juce::int32>  quit;
        std::atomic<juce::int32>  workerPid;
        std::atomic<juce::int32>  latency;
        std::atomic<juce::uint32> heartbeat;
        std::atomic<juce::int32>  lastTouchedIndex;
        std::atomic<juce::uint32> lastTouchedCounter;

        // file d'événements de paramètres hôte -> worker (SPSC)
        std::atomic<juce::uint32> paramWrite, paramRead;
        ParamEvent paramEvents[maxParamEvents];

        // valeurs courantes des paramètres worker -> hôte
        std::atomic<juce::int32> numParams;
        std::atomic<float> paramValues[maxParams];

        std::atomic<juce::int32> numMidi;
        MidiEvent midi[maxMidiEvents];

        alignas (64) float audio[maxPluginChannels][maxBlockSize];
    };

    static_assert (std::atomic<juce::uint32>::is_always_lock_free, "atomiques inter-process requis");
    static_assert (std::atomic<float>::is_always_lock_free, "atomiques inter-process requis");

    //==========================================================================
    // Messages de contrôle
    inline juce::MemoryBlock encode (const juce::ValueTree& v)
    {
        juce::MemoryOutputStream mos;
        v.writeToStream (mos);
        return mos.getMemoryBlock();
    }

    inline juce::ValueTree decode (const juce::MemoryBlock& mb)
    {
        return juce::ValueTree::readFromData (mb.getData(), mb.getSize());
    }

    namespace ids
    {
        #define BAL_ID(x) static const juce::Identifier x { #x };
        BAL_ID (init) BAL_ID (load) BAL_ID (loaded) BAL_ID (prepare) BAL_ID (setState) BAL_ID (getState)
        BAL_ID (state) BAL_ID (ack) BAL_ID (showEditor) BAL_ID (editorClosed) BAL_ID (lockEditor) BAL_ID (scan) BAL_ID (scanResult)
        BAL_ID (rid) BAL_ID (shm) BAL_ID (sem) BAL_ID (desc) BAL_ID (sr) BAL_ID (block) BAL_ID (channels)
        BAL_ID (name) BAL_ID (numIn) BAL_ID (numOut) BAL_ID (latency) BAL_ID (params) BAL_ID (param)
        BAL_ID (ok) BAL_ID (error) BAL_ID (data) BAL_ID (show) BAL_ID (format) BAL_ID (file) BAL_ID (plugins)
        BAL_ID (ready) BAL_ID (placement)
        #undef BAL_ID
    }
}
