/*  BAL — La Boîte A Live
    Hôte de plugins pour le spectacle vivant : racks de plugins, multi-moteurs audio,
    sandbox anti-crash, snapshots, contrôle MIDI/OSC, automation sur timecode.

    Conçu par French AV — développé avec Claude (Anthropic). Licence AGPLv3. */

#include "UI/MainComponent.h"
#include "UI/BalLookAndFeel.h"
#include "UI/SettingsWindows.h"
#include "UI/AppSettings.h"
#include "Sandbox/SandboxWorker.h"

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

        static juce::PropertiesFile* getProperties()
        {
            static std::unique_ptr<juce::PropertiesFile> props;
            if (props == nullptr)
            {
                juce::PropertiesFile::Options o;
                o.applicationName = "BAL";
                o.filenameSuffix = ".settings";
                o.folderName = "BAL";
                o.osxLibrarySubFolder = "Application Support";
                props = std::make_unique<juce::PropertiesFile> (o);
            }
            return props.get();
        }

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

            // préférences d'affichage (la langue d'abord : tous les textes en dépendent)
            bal::setLanguage (AppSettings::get().getValue ("language", "fr") == "en");
            ui::applyTheme (AppSettings::daylight());
            ui::textScale = AppSettings::textScale();
            lookAndFeel.applyColours();
            juce::Desktop::getInstance().setGlobalScaleFactor (AppSettings::uiScale());
            PluginWindow::keepOnTop.store (AppSettings::pluginsOnTop());
            juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);
            juce::Typeface::clearTypefaceCache(); // polices Barlow intégrées
            pluginManager = std::make_unique<PluginManager>();
            pluginManager->sandboxThirdPartyByDefault = AppSettings::sandboxDefault();
            session = std::make_unique<Session> (*pluginManager);

            // Reprise : dernière session ouverte, sinon session neuve
            juce::StringArray errors;
            const auto last = juce::File (MainWindow::getProperties()->getValue ("lastSession"));
            auto fileArg = juce::File::getCurrentWorkingDirectory().getChildFile (commandLine.unquoted().trim());
            if (commandLine.trim().isNotEmpty() && fileArg.existsAsFile() && fileArg.hasFileExtension ("bal"))
                session->loadFromFile (fileArg, errors);
            else if (last.existsAsFile())
                session->loadFromFile (last, errors);
            else
                session->newSession();
            if (session->getEngines().empty()) session->newSession();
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
            if (session != nullptr && session->currentFile.existsAsFile())
                MainWindow::getProperties()->setValue ("lastSession", session->currentFile.getFullPathName());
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
            mainWindow->content->confirmDiscard ([] { juce::JUCEApplication::quit(); });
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
    };
}

START_JUCE_APPLICATION (bal::BalApplication)
