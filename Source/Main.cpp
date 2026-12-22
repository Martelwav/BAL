/*  BAL — La Boîte A Live
    Hôte de plugins pour le spectacle vivant : racks de plugins, multi-moteurs audio,
    sandbox anti-crash, snapshots, contrôle MIDI/OSC, automation sur timecode.

    Conçu par French AV — développé avec Claude (Anthropic). Licence AGPLv3. */

#include "UI/MainComponent.h"
#include "UI/BalLookAndFeel.h"
#include "UI/SettingsWindows.h"
#include "UI/AppSettings.h"
#include "Sandbox/SandboxWorker.h"
#include "Sandbox/SandboxRunner.h"
#include "Core/AudioThreadPriority.h"
#include "Core/RackWorkerPool.h"

namespace bal
{
    class MainWindow : public juce::DocumentWindow
    {
    public:
        MainWindow (Session& s)
            : DocumentWindow (BAL_TR ("La Boîte A Live"), ui::col::bg, DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            content = new ui::MainComponent (s);
            setContentOwned (content, true);
            setResizable (true, true);
            setResizeLimits (1100, 700, 10000, 10000);
            if (! restoreWindowStateFromString (getProperties()->getValue ("window")))
                centreWithSize (1440, 900);
            setVisible (true);
            content->grabKeyboardFocus();
        }

        /** Recrée l'interface (thème clair / sombre, taille du texte) sans toucher à l'audio. */
        void rebuildContent (Session& s)
        {
            content = nullptr;
            clearContentComponent();
            setBackgroundColour (ui::col::bg);
            content = new ui::MainComponent (s);
            setContentOwned (content, false);
            content->setBounds (getContentComponentBorder().subtractedFrom (getLocalBounds()));
            content->grabKeyboardFocus();
            repaint();
        }

        ~MainWindow() override
        {
            getProperties()->setValue ("window", getWindowStateAsString());
        }

        void closeButtonPressed() override
        {
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        }

        /** Même fichier que AppSettings : deux PropertiesFile sur BAL.settings s'écrasaient mutuellement
            à la fermeture (Windows : même chemin) et des réglages se perdaient. */
        static juce::PropertiesFile* getProperties()   { return &bal::AppSettings::get(); }

        ui::MainComponent* content = nullptr;
    };

    //==========================================================================
    class BalApplication : public juce::JUCEApplication
    {
    public:
        const juce::String getApplicationName() override    { return "La Boite A Live"; }
        const juce::String getApplicationVersion() override { return BAL_VERSION_STRING; }
        bool moreThanOneInstanceAllowed() override          { return true; } // nécessaire pour les process sandbox

        void initialise (const juce::String& commandLine) override
        {
            // Mode process sandbox : pas d'interface, le worker héberge un plugin.
            if (startSandboxWorkerIfNeeded (commandLine)) return;

            // rapport de plantage : pile d'appels écrite dans Documents/BAL/Plantages (à envoyer pour diagnostic)
            juce::SystemStats::setApplicationCrashHandler ([] (void*)
            {
                const auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("BAL").getChildFile ("Plantages");
                dir.createDirectory();
                juce::String txt;
                txt << "BAL " << BAL_VERSION_STRING << "  " << juce::Time::getCurrentTime().toString (true, true, true, true) << "\n"
                    << juce::SystemStats::getOperatingSystemName() << "\n\n" << juce::SystemStats::getStackBacktrace();
                dir.getChildFile ("BAL-plantage-" + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S") + ".txt").replaceWithText (txt);
            });

            // préférences d'affichage (la langue d'abord : tous les textes en dépendent)
            bal::setLanguage (AppSettings::get().getValue ("language", "fr") == "en");
            ui::applyTheme (AppSettings::daylight());
            ui::textScale = AppSettings::textScale();
            lookAndFeel.applyColours();
            juce::Desktop::getInstance().setGlobalScaleFactor (AppSettings::uiScale());
            PluginWindow::keepOnTop.store (AppSettings::pluginsOnTop());
            AudioEngine::matchDriverRate.store (AppSettings::matchDriverRate());
            RackWorkerPool::enabled.store (AppSettings::multicore());
            audioThreadPriority::configureProcessForLive();   // minuterie 1 ms, pas d'EcoQoS, pas de veille
            juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);
            juce::Typeface::clearTypefaceCache(); // polices Barlow intégrées
            pluginManager = std::make_unique<PluginManager>();
            pluginManager->sandboxThirdPartyByDefault = AppSettings::sandboxDefault();
            SandboxRunner::budgetFraction.store (juce::jlimit (0.1f, 0.95f, (float) AppSettings::get().getDoubleValue ("sandboxBudget", 0.6)));
            SandboxRunner::hangTimeoutMs.store (juce::jlimit (100.0, 3000.0, AppSettings::get().getDoubleValue ("sandboxHangMs", 500.0)));
            session = std::make_unique<Session> (*pluginManager);

            // Reprise : la session revient telle qu'elle était à la fermeture (ou au plantage / coupure de courant),
            // y compris les modifications non enregistrées, grâce à la sauvegarde automatique.
            // Exceptions : un .bal ouvert explicitement, ou « Ne pas enregistrer » choisi en quittant.
            juce::StringArray errors;
            auto* props = MainWindow::getProperties();
            const bool crashed   = props->getBoolValue ("running", false);
            const bool discarded = props->getBoolValue ("discardOnQuit", false);
            props->setValue ("running", true);
            props->setValue ("discardOnQuit", false);
            props->saveIfNeeded();

            const auto last = juce::File (props->getValue ("lastSession"));
            auto fileArg = juce::File::getCurrentWorkingDirectory().getChildFile (commandLine.unquoted().trim());
            juce::String info;
            bool loaded = false;
            if (commandLine.trim().isNotEmpty() && fileArg.existsAsFile() && fileArg.hasFileExtension ("bal"))
                loaded = session->loadFromFile (fileArg, errors);
            if (! loaded && (crashed || ! discarded))
                for (auto& f : { Session::getAutosaveFile(), Session::getAutosavePreviousFile() })
                    if (! loaded && f.existsAsFile())
                        loaded = session->restoreAutosave (f, errors, info);
            if (! loaded && last.existsAsFile())
                loaded = session->loadFromFile (last, errors);
            if (! loaded || session->getEngines().empty()) session->newSession();
            if (crashed && info.isNotEmpty())
                info = BAL_TR ("BAL ne s'était pas fermé normalement. ") + info;
            if (crashed)
            {
                const auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("BAL").getChildFile ("Plantages");
                auto reports = dir.findChildFiles (juce::File::findFiles, false, "BAL-plantage-*.txt");
                if (! reports.isEmpty())
                {
                    std::sort (reports.begin(), reports.end(), [] (const juce::File& a, const juce::File& b) { return a.getLastModificationTime() < b.getLastModificationTime(); });
                    info << (info.isNotEmpty() ? "  " : "") << BAL_TR ("Rapport de plantage : ") << reports.getLast().getFullPathName();
                }
            }
            if (info.isNotEmpty()) session->notify (info);
            if (AppSettings::get().getBoolValue ("remoteOn", false))
            {
                const auto err = session->remote->start (AppSettings::get().getIntValue ("remotePort", 8080), AppSettings::get().getValue ("remotePin"));
                session->notify (err.isEmpty() ? BAL_TR ("Télécommande active : ") + session->remote->getUrls().joinIntoString ("  ") : BAL_TR ("Télécommande : ") + err);
            }
            for (auto& e : errors) session->notify (e);

            mainWindow = std::make_unique<MainWindow> (*session);
            ui::rebuildUi = [this]
            {
                lookAndFeel.applyColours();
                if (mainWindow != nullptr) mainWindow->rebuildContent (*session);
                ui::SettingsWindow::refreshIfOpen (*session);
            };
        }

        void shutdown() override
        {
            if (isSandboxWorkerProcess()) { shutdownSandboxWorker(); return; }
            audioThreadPriority::restoreProcess();
            if (session != nullptr)
            {
                if (session->currentFile.existsAsFile())
                    MainWindow::getProperties()->setValue ("lastSession", session->currentFile.getFullPathName());
                if (! discardOnQuit) session->autosaveNow (true);   // état exact à la fermeture
            }
            MainWindow::getProperties()->setValue ("discardOnQuit", discardOnQuit);
            MainWindow::getProperties()->setValue ("running", false);
            MainWindow::getProperties()->saveIfNeeded();
            ui::SettingsWindow::closeIfOpen();
            ui::rebuildUi = nullptr;
            AppSettings::get().saveIfNeeded();
            mainWindow.reset();
            session.reset();
            pluginManager.reset();
            juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
        }

        void systemRequestedQuit() override
        {
            if (isSandboxWorkerProcess() || mainWindow == nullptr || mainWindow->content == nullptr) { quit(); return; }
            mainWindow->content->confirmDiscard ([this]
            {
                // encore « modifiée » ici = l'utilisateur a choisi « Ne pas enregistrer »
                discardOnQuit = session != nullptr && session->dirty.load();
                juce::JUCEApplication::quit();
            });
        }

        void anotherInstanceStarted (const juce::String& commandLine) override
        {
            // macOS : ouverture d'un .bal depuis le Finder
            const juce::File f (commandLine.unquoted().trim());
            if (mainWindow != nullptr && mainWindow->content != nullptr && f.hasFileExtension ("bal"))
                mainWindow->content->openFile (f);
        }

    private:
        ui::BalLookAndFeel lookAndFeel;
        std::unique_ptr<PluginManager> pluginManager;
        std::unique_ptr<Session> session;
        std::unique_ptr<MainWindow> mainWindow;
        bool discardOnQuit = false;
    };
}

START_JUCE_APPLICATION (bal::BalApplication)
