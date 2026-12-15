#pragma once

#include "../BalCommon.h"

namespace bal
{
    /** Point d'entrée du mode sandbox. Si la ligne de commande correspond à un process sandbox,
        crée le worker et retourne true : l'appelant doit alors simplement faire tourner la boucle de messages. */
    bool startSandboxWorkerIfNeeded (const juce::String& commandLine);

    /** Le process courant est-il un worker sandbox ? */
    bool isSandboxWorkerProcess();

    void shutdownSandboxWorker();
}
