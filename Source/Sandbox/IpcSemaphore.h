#pragma once

#include "../BalCommon.h"

namespace bal
{
    /** Sémaphore nommé inter-process (Windows : CreateSemaphore, macOS/Linux : sem_open). */
    class IpcSemaphore
    {
    public:
        IpcSemaphore() = default;
        ~IpcSemaphore();

        bool create (const juce::String& name);   // côté hôte
        bool open (const juce::String& name);     // côté worker
        void close();

        void post() noexcept;
        /** Attend un signal. timeoutMs < 0 = infini. Retourne true si signalé. */
        bool wait (int timeoutMs) noexcept;

        bool isValid() const noexcept { return handle != nullptr; }

        static juce::String makeUniqueName();

        /** PID du process courant, et test de vie d'un autre process (les zombies comptent comme morts). */
        static int currentProcessId();
        static bool isProcessAlive (int pid);
        /** Windows : autorise un autre process (la sandbox) à passer sa fenêtre au premier plan. */
        static void allowForeground (int pid);
        /** Passe une fenêtre native au premier plan (Windows : contourne le blocage du focus). */
        static void forceForeground (void* nativeHandle);

    private:
        void* handle = nullptr;
        juce::String ownedName;
        bool owner = false;
        JUCE_DECLARE_NON_COPYABLE (IpcSemaphore)
    };
}
