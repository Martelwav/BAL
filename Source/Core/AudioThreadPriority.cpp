#include "AudioThreadPriority.h"

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

namespace bal::audioThreadPriority
{
   #if JUCE_WINDOWS
    namespace detail
    {
        using SetFn   = HANDLE (WINAPI*) (LPCWSTR, LPDWORD);
        using RevertFn = BOOL (WINAPI*) (HANDLE);
        struct Avrt
        {
            Avrt()
            {
                if (auto m = LoadLibraryW (L"avrt.dll"))
                {
                    set    = (SetFn)    (void*) GetProcAddress (m, "AvSetMmThreadCharacteristicsW");
                    revert = (RevertFn) (void*) GetProcAddress (m, "AvRevertMmThreadCharacteristics");
                }
            }
            SetFn set = nullptr;
            RevertFn revert = nullptr;
        };
        inline Avrt& avrt() { static Avrt a; return a; }
        inline thread_local HANDLE mmcss = nullptr;
        inline thread_local bool tried = false;
    }
   #endif

    /** Inscrit le thread courant dans le planificateur multimédia de Windows (MMCSS « Pro Audio »),
        comme REAPER : priorité garantie même quand d'autres programmes chargent la machine.
        Une seule fois par thread ; sans effet hors Windows. Sûr depuis le thread audio (un seul appel). */
    void enterProAudio()
    {
       #if JUCE_WINDOWS
        if (detail::tried) return;
        detail::tried = true;
        if (auto* f = detail::avrt().set)
        {
            DWORD task = 0;
            detail::mmcss = f (L"Pro Audio", &task);
        }
       #endif
    }

    void leaveProAudio()
    {
       #if JUCE_WINDOWS
        if (detail::mmcss != nullptr && detail::avrt().revert != nullptr) detail::avrt().revert (detail::mmcss);
        detail::mmcss = nullptr;
       #endif
    }

    /** Thread audio : MMCSS déjà en place ? (statistique, Windows seulement) */
    bool isProAudio()
    {
       #if JUCE_WINDOWS
        return detail::mmcss != nullptr;
       #else
        return false;
       #endif
    }

    /** Réglages du process pour le direct (Windows), à appeler au démarrage :
        - minuterie système à 1 ms (réveils précis des threads audio et des sandbox) ;
        - pas de bridage « économie d'énergie » (EcoQoS) quand la fenêtre de BAL n'est pas au premier plan ;
        - priorité du process au-dessus de la normale ;
        - pas de mise en veille de l'ordinateur ni de l'écran pendant que BAL tourne. */
    void configureProcessForLive()
    {
       #if JUCE_WINDOWS
        using TimeBeginFn = UINT (WINAPI*) (UINT);
        if (auto m = LoadLibraryW (L"winmm.dll"))
            if (auto f = (TimeBeginFn) (void*) GetProcAddress (m, "timeBeginPeriod")) f (1);

        // PROCESS_POWER_THROTTLING_STATE (Windows 10 1709+), chargé dynamiquement
        struct PowerThrottling { ULONG Version, ControlMask, StateMask; };
        using SetProcInfoFn = BOOL (WINAPI*) (HANDLE, int, LPVOID, DWORD);
        if (auto k = GetModuleHandleW (L"kernel32.dll"))
            if (auto f = (SetProcInfoFn) (void*) GetProcAddress (k, "SetProcessInformation"))
            {
                PowerThrottling s { 1, 0x1 /* EXECUTION_SPEED */, 0 /* bridage désactivé */ };
                f (GetCurrentProcess(), 4 /* ProcessPowerThrottling */, &s, sizeof (s));
            }

        SetPriorityClass (GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
        SetThreadExecutionState (ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
       #endif
    }

    void restoreProcess()
    {
       #if JUCE_WINDOWS
        using TimeEndFn = UINT (WINAPI*) (UINT);
        if (auto m = GetModuleHandleW (L"winmm.dll"))
            if (auto f = (TimeEndFn) (void*) GetProcAddress (m, "timeEndPeriod")) f (1);
        SetThreadExecutionState (ES_CONTINUOUS);
       #endif
    }
}
