#pragma once
#include "../BalCommon.h"
#include "Rack.h"
#include "AudioThreadPriority.h"

namespace bal
{
    /** Traitement multicœur des racks d'un moteur (comme le « multiprocessing » de REAPER).

        Les racks d'un même moteur sont indépendants : chacun lit les entrées (lecture seule) et
        ajoute son résultat aux sorties. Avec plusieurs racks, chaque rack calcule dans son propre
        tampon de sortie, sur le thread audio et sur des threads de travail temps réel ; le thread
        audio additionne ensuite les tampons dans l'ordre (résultat identique au traitement en série).

        Les plugins en sandbox attendent leur process externe : en parallèle, plusieurs sandbox
        tournent en même temps au lieu de s'additionner.

        Jamais d'allocation ni de verrou bloquant sur le thread audio : les tampons sont préparés sur
        le thread message ; s'ils sont en cours de préparation (try-lock raté), trop petits ou s'il
        n'y a qu'un rack, on traite en série comme avant. */
    class RackWorkerPool
    {
    public:
        /** Réglage global (Réglages > Audio) : traitement multicœur actif. */
        static inline std::atomic<bool> enabled { true };
        /** Threads de travail par moteur (en plus du thread audio). */
        static int defaultWorkers() { return juce::jlimit (0, 7, juce::SystemStats::getNumCpus() - 1); }

        RackWorkerPool() = default;
        ~RackWorkerPool() { stopWorkers(); }

        /** Thread message : tampons pour `numRacks` racks de `numOut` sorties et `block` échantillons. */
        void prepare (int numRacks, int numOut, int block)
        {
            numRacks = juce::jlimit (0, maxRacks, numRacks);
            numOut = juce::jlimit (1, 64, numOut);
            block = juce::jlimit (16, maxBlockSize, block);
            if (numRacks >= 2 && enabled.load()) startWorkers();
            const juce::SpinLock::ScopedLockType sl (lock);
            if ((int) scratch.size() >= numRacks && channels >= numOut && capacity >= block) return;
            channels = juce::jmax (channels, numOut);
            capacity = juce::jmax (capacity, block);
            scratch.resize ((size_t) juce::jmax ((int) scratch.size(), numRacks));
            for (auto& b : scratch) b.setSize (channels, capacity, false, true, false);
        }

        int getNumWorkers() const { return numWorkers.load (std::memory_order_acquire); }
        /** Nombre de blocs traités en parallèle (statistique / tests). */
        juce::uint64 getParallelBlocks() const { return parallelBlocks.load (std::memory_order_relaxed); }

        /** Thread audio. Renvoie false si rien n'a été fait : l'appelant traite alors en série. */
        bool process (Rack* const* racks, int count, const float* const* in, int numIn,
                      float* const* out, int numOut, int n, const RemoteInputs* remote)
        {
            const int nw = numWorkers.load (std::memory_order_acquire);
            if (count < 2 || nw == 0 || ! enabled.load (std::memory_order_relaxed)) return false;
            const juce::SpinLock::ScopedTryLockType sl (lock);
            if (! sl.isLocked() || count > (int) scratch.size() || n > capacity || numOut > channels) return false;

            // tampons de sortie privés, remis à zéro (les racks y ajoutent leur résultat)
            for (int r = 0; r < count; ++r)
            {
                auto& b = scratch[(size_t) r];
                for (int c = 0; c < numOut; ++c)
                {
                    ptrs[(size_t) r][(size_t) c] = out[c] != nullptr ? b.getWritePointer (c) : nullptr;
                    if (out[c] != nullptr) juce::FloatVectorOperations::clear (b.getWritePointer (c), n);
                }
            }
            job.racks = racks; job.in = in; job.numIn = numIn; job.numOut = numOut; job.n = n; job.remote = remote;
            done.store (0, std::memory_order_relaxed);
            next.store ((juce::uint64) count << 32, std::memory_order_release);   // publie le travail
            const int wake = juce::jmin (nw, count - 1);
            for (int w = 0; w < wake; ++w) workers[(size_t) w]->wake.signal();

            runJobs();                                               // le thread audio travaille aussi
            while (done.load (std::memory_order_acquire) < count)    // attente des racks pris par les autres
                std::this_thread::yield();
            next.store (0, std::memory_order_release);               // fermé jusqu'au prochain bloc

            for (int r = 0; r < count; ++r)
                for (int c = 0; c < numOut; ++c)
                    if (out[c] != nullptr) juce::FloatVectorOperations::add (out[c], ptrs[(size_t) r][(size_t) c], n);
            parallelBlocks.fetch_add (1, std::memory_order_relaxed);
            return true;
        }

    private:
        static constexpr int maxRacks = 64;

        struct Job
        {
            Rack* const* racks = nullptr;
            const float* const* in = nullptr;
            int numIn = 0, numOut = 0, n = 0;
            const RemoteInputs* remote = nullptr;
        };

        void runJobs()
        {
            for (;;)
            {
                // numéro et nombre de racks lus d'un seul coup : un thread en retard sur le bloc précédent
                // ne peut pas confondre avec le bloc suivant et traiter un rack deux fois
                const auto s = next.fetch_add (1, std::memory_order_acq_rel);
                const auto i = (juce::uint32) s;
                if (i >= (juce::uint32) (s >> 32)) return;
                job.racks[i]->process (job.in, job.numIn, ptrs[(size_t) i].data(), job.numOut, job.n, job.remote);
                done.fetch_add (1, std::memory_order_acq_rel);
            }
        }

        struct Worker : juce::Thread
        {
            explicit Worker (RackWorkerPool& p, int k) : juce::Thread ("BAL racks " + juce::String (k)), pool (p) {}
            void run() override
            {
                audioThreadPriority::enterProAudio();
                juce::ScopedNoDenormals noDenormals;
                while (! threadShouldExit())
                {
                    wake.wait (200);
                    if (threadShouldExit()) break;
                    pool.runJobs();
                }
                audioThreadPriority::leaveProAudio();
            }
            juce::WaitableEvent wake;
            RackWorkerPool& pool;
        };

        void startWorkers()
        {
            if (! workers.empty()) return;
            const int k = defaultWorkers();
            for (int i = 0; i < k; ++i)
            {
                auto w = std::make_unique<Worker> (*this, i + 1);
                if (! w->startRealtimeThread (juce::Thread::RealtimeOptions().withPriority (9)))
                    w->startThread (juce::Thread::Priority::highest);
                workers.push_back (std::move (w));
            }
            numWorkers.store ((int) workers.size(), std::memory_order_release);   // le thread audio ne lit la liste qu'une fois complète
        }

        void stopWorkers()
        {
            numWorkers.store (0, std::memory_order_release);
            for (auto& w : workers) w->signalThreadShouldExit();
            for (auto& w : workers) { w->wake.signal(); w->stopThread (2000); }
            workers.clear();
        }

        juce::SpinLock lock;
        std::vector<juce::AudioBuffer<float>> scratch;
        int channels = 0, capacity = 0;
        std::array<std::array<float*, 64>, maxRacks> ptrs {};
        Job job;
        std::atomic<juce::uint64> next { 0 };    // nombre de racks (32 bits hauts) | prochain numéro (32 bits bas) ; 0 = fermé
        std::atomic<int> done { 0 }, numWorkers { 0 };
        std::atomic<juce::uint64> parallelBlocks { 0 };
        std::vector<std::unique_ptr<Worker>> workers;
    };
}
