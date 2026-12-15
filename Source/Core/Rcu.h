#pragma once

#include "../BalCommon.h"

namespace bal
{
    /** Liste lue par le thread audio SANS verrou ni attente (lecture-copie-mise à jour).

        - Le thread message modifie une copie puis la publie d'un seul échange atomique.
        - Le thread audio lit la liste publiée via ReadScope : jamais de verrou, jamais d'attente,
          jamais de bloc sauté (c'était la cause de décrochages : un tryLock raté = un bloc perdu).
        - Les anciennes versions sont libérées sur le thread message, quand plus aucun lecteur
          ne peut les utiliser (compteur de lecteurs actifs revenu à zéro après la publication). */
    template <typename T>
    class RcuList
    {
    public:
        using List = std::vector<std::shared_ptr<T>>;

        RcuList() : current (new List()) {}
        ~RcuList()
        {
            delete current.load();
            for (auto* g : retired) delete g;
        }

        /** Copie de la liste (thread message). */
        List get() const
        {
            const juce::SpinLock::ScopedLockType sl (writeLock);
            return *current.load (std::memory_order_acquire);
        }

        /** Modifie la liste (thread message). Les objets retirés sont détruits plus tard, ici. */
        template <typename Fn>
        void modify (Fn&& fn)
        {
            {
                const juce::SpinLock::ScopedLockType sl (writeLock);
                auto* next = new List (*current.load (std::memory_order_acquire));
                fn (*next);
                auto* old = current.exchange (next, std::memory_order_seq_cst);
                retired.push_back (old);
            }
            collect();
        }

        /** Libère les versions retirées si aucun lecteur n'est actif. */
        void collect()
        {
            std::vector<List*> toDelete;
            {
                const juce::SpinLock::ScopedLockType sl (writeLock);
                if (retired.empty() || readers.load (std::memory_order_seq_cst) != 0) return;
                toDelete.swap (retired);
            }
            for (auto* g : toDelete) delete g;   // destructions hors verrou
        }

        /** Attend (borné) qu'aucun lecteur ne soit actif. */
        bool waitForReaders (int timeoutMs = 200) const
        {
            const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
            while (readers.load (std::memory_order_seq_cst) != 0)
            {
                if (juce::Time::getMillisecondCounter() > end) return false;
                std::this_thread::yield();
            }
            return true;
        }

        /** Lecture temps réel. */
        struct ReadScope
        {
            explicit ReadScope (const RcuList& l) noexcept : owner (l)
            {
                owner.readers.fetch_add (1, std::memory_order_seq_cst);
                list = owner.current.load (std::memory_order_seq_cst);
            }
            ~ReadScope() noexcept { owner.readers.fetch_sub (1, std::memory_order_seq_cst); }
            const List& operator*() const noexcept  { return *list; }
            const List* operator->() const noexcept { return list; }
            const RcuList& owner;
            const List* list;
            JUCE_DECLARE_NON_COPYABLE (ReadScope)
        };

        std::atomic<int>& readerCount() const { return readers; }

    private:
        std::atomic<List*> current;
        mutable std::atomic<int> readers { 0 };
        mutable juce::SpinLock writeLock;
        std::vector<List*> retired;
    };
}
