#pragma once
#include "../BalCommon.h"

namespace bal::audioThreadPriority
{
    /** Inscrit le thread courant dans le planificateur multimédia de Windows (MMCSS « Pro Audio »),
        comme REAPER : priorité garantie même quand d'autres programmes chargent la machine.
        Une seule fois par thread ; sans effet hors Windows. Sûr depuis le thread audio (un seul appel). */
    void enterProAudio();
    void leaveProAudio();
    /** Le thread courant est-il inscrit en MMCSS ? (Windows seulement) */
    bool isProAudio();
    /** Réglages du process pour le direct (Windows) : minuterie 1 ms, pas de bridage EcoQoS,
        priorité au-dessus de la normale, pas de mise en veille pendant que BAL tourne. */
    void configureProcessForLive();
    void restoreProcess();
}
