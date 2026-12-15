#include "IpcSemaphore.h"

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#else
 #include <semaphore.h>
 #include <fcntl.h>
 #include <sys/stat.h>
 #include <time.h>
 #include <errno.h>
 #include <signal.h>
 #include <unistd.h>
 #if JUCE_MAC
  #include <sys/sysctl.h>
 #endif
#endif

namespace bal
{
    IpcSemaphore::~IpcSemaphore() { close(); }

    juce::String IpcSemaphore::makeUniqueName()
    {
        // macOS limite les noms à 31 caractères
        auto r = juce::String::toHexString ((juce::int64) juce::Random::getSystemRandom().nextInt64()).substring (0, 10);
       #if JUCE_WINDOWS
        return "Local\\BAL_" + r;
       #else
        return "/bal" + r;
       #endif
    }

   #if JUCE_WINDOWS
    int IpcSemaphore::currentProcessId() { return (int) GetCurrentProcessId(); }

    bool IpcSemaphore::isProcessAlive (int pid)
    {
        if (pid <= 0) return true; // inconnu : on suppose vivant
        HANDLE h = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, (DWORD) pid);
        if (h == nullptr) return false;
        const bool alive = WaitForSingleObject (h, 0) == WAIT_TIMEOUT;
        CloseHandle (h);
        return alive;
    }

    bool IpcSemaphore::create (const juce::String& name)
    {
        close();
        handle = CreateSemaphoreW (nullptr, 0, 0x7fffffff, name.toWideCharPointer());
        owner = true; ownedName = name;
        return handle != nullptr;
    }

    bool IpcSemaphore::open (const juce::String& name)
    {
        close();
        handle = OpenSemaphoreW (SEMAPHORE_ALL_ACCESS, FALSE, name.toWideCharPointer());
        return handle != nullptr;
    }

    void IpcSemaphore::close()
    {
        if (handle != nullptr) CloseHandle ((HANDLE) handle);
        handle = nullptr;
    }

    void IpcSemaphore::post() noexcept
    {
        if (handle != nullptr) ReleaseSemaphore ((HANDLE) handle, 1, nullptr);
    }

    bool IpcSemaphore::wait (int timeoutMs) noexcept
    {
        if (handle == nullptr) return false;
        return WaitForSingleObject ((HANDLE) handle, timeoutMs < 0 ? INFINITE : (DWORD) timeoutMs) == WAIT_OBJECT_0;
    }
   #else
    int IpcSemaphore::currentProcessId() { return (int) getpid(); }

    bool IpcSemaphore::isProcessAlive (int pid)
    {
        if (pid <= 0) return true;
        if (kill ((pid_t) pid, 0) != 0 && errno == ESRCH) return false;
       #if JUCE_LINUX || JUCE_BSD
        // un process planté reste "zombie" tant que son parent ne l'a pas récupéré
        juce::File stat ("/proc/" + juce::String (pid) + "/stat");
        const auto content = stat.loadFileAsString();
        if (content.isEmpty()) return false;
        const auto afterName = content.fromLastOccurrenceOf (")", false, false).trimStart();
        return ! afterName.startsWithChar ('Z') && ! afterName.startsWithChar ('X');
       #elif JUCE_MAC
        struct kinfo_proc info {};
        size_t size = sizeof (info);
        int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, pid };
        if (sysctl (mib, 4, &info, &size, nullptr, 0) != 0 || size == 0) return false;
        return info.kp_proc.p_stat != SZOMB;
       #else
        return true;
       #endif
    }

    bool IpcSemaphore::create (const juce::String& name)
    {
        close();
        sem_unlink (name.toRawUTF8());
        auto* s = sem_open (name.toRawUTF8(), O_CREAT | O_EXCL, 0600, 0);
        if (s == SEM_FAILED) return false;
        handle = s; owner = true; ownedName = name;
        return true;
    }

    bool IpcSemaphore::open (const juce::String& name)
    {
        close();
        auto* s = sem_open (name.toRawUTF8(), 0);
        if (s == SEM_FAILED) return false;
        handle = s;
        return true;
    }

    void IpcSemaphore::close()
    {
        if (handle != nullptr) sem_close ((sem_t*) handle);
        if (owner && ownedName.isNotEmpty()) sem_unlink (ownedName.toRawUTF8());
        handle = nullptr; owner = false; ownedName = {};
    }

    void IpcSemaphore::post() noexcept
    {
        if (handle != nullptr) sem_post ((sem_t*) handle);
    }

    bool IpcSemaphore::wait (int timeoutMs) noexcept
    {
        if (handle == nullptr) return false;
        auto* s = (sem_t*) handle;
        if (timeoutMs < 0)
        {
            while (sem_wait (s) != 0) { if (errno != EINTR) return false; }
            return true;
        }
       #if JUCE_LINUX || JUCE_BSD
        timespec ts;
        clock_gettime (CLOCK_REALTIME, &ts);
        ts.tv_sec += timeoutMs / 1000;
        ts.tv_nsec += (long) (timeoutMs % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
        while (sem_timedwait (s, &ts) != 0)
            if (errno != EINTR) return false;
        return true;
       #else
        // macOS n'a pas sem_timedwait : attente par essais successifs (seulement utilisé hors chemin audio)
        const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
        while (sem_trywait (s) != 0)
        {
            if (juce::Time::getMillisecondCounter() >= end) return false;
            juce::Thread::sleep (1);
        }
        return true;
       #endif
    }
   #endif
}

namespace bal
{
    void IpcSemaphore::allowForeground (int pid)
    {
       #if JUCE_WINDOWS
        if (pid > 0) ::AllowSetForegroundWindow ((DWORD) pid);
       #else
        juce::ignoreUnused (pid);
       #endif
    }

    void IpcSemaphore::forceForeground (void* h)
    {
       #if JUCE_WINDOWS
        if (auto hwnd = (HWND) h)
        {
            ::ShowWindow (hwnd, SW_SHOWNORMAL);
            ::SetWindowPos (hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            ::SetWindowPos (hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            ::SetForegroundWindow (hwnd);
            ::BringWindowToTop (hwnd);
        }
       #else
        juce::ignoreUnused (h);
       #endif
    }
}
