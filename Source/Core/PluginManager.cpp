#include "PluginManager.h"
#include "../Plugins/InternalPlugins.h"
#include "../Sandbox/SandboxRunner.h"
#include <thread>
#include <atomic>

namespace bal
{
    //==========================================================================
    namespace
    {
        // fichier dont l'analyse a été interrompue par Annuler : JUCE l'aurait mis en liste noire à tort
        std::mutex& cancelMutex() { static std::mutex m; return m; }
        juce::String& cancelledFile() { static juce::String f; return f; }
    }

    void PluginManager::forgetCancelledFile()
    {
        juce::String f;
        {
            const std::lock_guard<std::mutex> lg (cancelMutex());
            f = cancelledFile();
            cancelledFile() = {};
        }
        if (f.isNotEmpty()) knownPlugins.removeFromBlacklist (f);
    }

    class PluginManager::OutOfProcessScanner : public juce::KnownPluginList::CustomScanner
    {
    public:
        bool findPluginTypesFor (juce::AudioPluginFormat& format,
                                 juce::OwnedArray<juce::PluginDescription>& result,
                                 const juce::String& fileOrIdentifier) override
        {
            const std::lock_guard<std::mutex> lg (mutex);
            // le job du scanner (thread du scan) : Annuler le demande ici, il faut alors couper la requête en cours
            // (le scan tourne dans un juce::Thread : Annuler (ThreadWithProgressWindow) le fait sortir)
            auto* th = juce::Thread::getCurrentThread();
            auto exiting = [th] { return th != nullptr && th->threadShouldExit(); };
            for (int attempt = 0; attempt < 2; ++attempt)
            {
                if (exiting()) { rememberCancelled (fileOrIdentifier); return false; }
                if (proc == nullptr || proc->connectionLost.load())
                {
                    proc = std::make_unique<SandboxProcess>();
                    if (! proc->launch()) { proc.reset(); return false; }
                }
                juce::ValueTree req (sandbox::ids::scan);
                req.setProperty (sandbox::ids::format, format.getName(), nullptr);
                req.setProperty (sandbox::ids::file, fileOrIdentifier, nullptr);
                // un WaveShell contient des centaines de plugins Waves, chacun instancié pendant l'analyse :
                // plusieurs minutes, d'où un délai bien plus long (avant 1.8.8 : 60 s -> scan abandonné)
                const int timeout = isSlowShellPlugin (fileOrIdentifier) ? 30 * 60 * 1000 : 3 * 60 * 1000;
                // surveillance : si l'utilisateur annule, on coupe la requête tout de suite (sinon elle bloque jusqu'au délai)
                std::atomic<bool> finished { false };
                activeProc.store (proc.get());
                std::thread watcher ([&]
                {
                    while (! finished.load())
                    {
                        if (exiting()) { if (auto* p = activeProc.load()) p->abortAll(); break; }
                        std::this_thread::sleep_for (std::chrono::milliseconds (50));
                    }
                });
                auto r = proc->request (req, timeout);
                finished.store (true);
                watcher.join();
                activeProc.store (nullptr);
                if (exiting()) { proc.reset(); rememberCancelled (fileOrIdentifier); return false; }
                if (r.isValid())
                {
                    for (auto c : r.getChildWithName (sandbox::ids::plugins))
                        if (auto xml = juce::parseXML (c[sandbox::ids::data].toString()))
                        {
                            auto d = std::make_unique<juce::PluginDescription>();
                            if (d->loadFromXml (*xml)) result.add (d.release());
                        }
                    return true;
                }
                // Le plugin a fait planter le scanner (ou ne répond plus) : on relance et on blackliste.
                if (proc != nullptr && proc->connectionLost.load()) { proc.reset(); return false; }
                proc.reset();
            }
            return false;
        }

        static void rememberCancelled (const juce::String& file)
        {
            const std::lock_guard<std::mutex> lg (cancelMutex());
            cancelledFile() = file;
        }

        void scanFinished() override { const std::lock_guard<std::mutex> lg (mutex); proc.reset(); }

    private:
        std::mutex mutex;
        std::unique_ptr<SandboxProcess> proc;
        std::atomic<SandboxProcess*> activeProc { nullptr };
    };

    //==========================================================================
    PluginManager::PluginManager()
    {
        bal::addDefaultPluginFormats (formatManager);
        knownPlugins.setCustomScanner (std::make_unique<OutOfProcessScanner>());
        loadKnownList();
    }

    PluginManager::~PluginManager()
    {
        saveKnownList();
    }

    juce::File PluginManager::getSettingsDirectory()
    {
       #if JUCE_MAC
        auto d = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support/BAL");
       #else
        auto d = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("BAL");
       #endif
        d.createDirectory();
        return d;
    }

    void PluginManager::saveKnownList()
    {
        if (auto xml = knownPlugins.createXml())
            xml->writeTo (getSettingsDirectory().getChildFile ("plugins.xml"));
    }

    void PluginManager::loadKnownList()
    {
        if (auto xml = juce::parseXML (getSettingsDirectory().getChildFile ("plugins.xml")))
            knownPlugins.recreateFromXml (*xml);
    }

    int PluginManager::unblacklistSlowShells()
    {
        int n = 0;
        for (auto& b : knownPlugins.getBlacklistedFiles())
            if (isSlowShellPlugin (b)) { knownPlugins.removeFromBlacklist (b); ++n; }
        return n;
    }

    juce::Array<juce::PluginDescription> PluginManager::getAllPlugins() const
    {
        juce::Array<juce::PluginDescription> all;
        for (auto& n : InternalPlugins::getNames()) all.add (InternalPlugins::makeDescription (n));
        all.addArray (knownPlugins.getTypes());
        return all;
    }

    juce::PopupMenu PluginManager::buildPluginMenu (int firstId, juce::Array<juce::PluginDescription>& outList) const
    {
        juce::PopupMenu menu, bal, byMaker;
        outList.clear();
        for (auto& n : InternalPlugins::getNames())
        {
            outList.add (InternalPlugins::makeDescription (n));
            bal.addItem (firstId + outList.size() - 1, n + BAL_TR ("   —   ") + InternalPlugins::getDescription (n));
        }
        menu.addSubMenu (BAL_TR ("Banque BAL (faible latence)"), bal);

        // constructeur > catégorie (EQ, Dynamics, Reverb…) > plugins : un gros éditeur (Waves) reste lisible
        struct Maker { std::map<juce::String, std::vector<juce::PluginDescription>> byCat; };
        std::map<juce::String, Maker> makers;
        auto types = knownPlugins.getTypes();
        std::sort (types.begin(), types.end(), [] (auto& a, auto& b) { return a.name.compareIgnoreCase (b.name) < 0; });
        for (auto& t : types)
        {
            const auto maker = t.manufacturerName.isEmpty() ? juce::String (BAL_TR ("Autres")) : t.manufacturerName;
            // VST3 : « Fx|EQ » ou « Fx|Dynamics|Comp » -> on garde le dernier niveau utile
            const auto parts = juce::StringArray::fromTokens (t.category, "|", "");
            juce::String cat = parts.isEmpty() ? juce::String() : parts[parts.size() - 1];
            if (cat.trim().isEmpty() || cat.equalsIgnoreCase ("Fx") || cat.equalsIgnoreCase ("Other")) cat = BAL_TR ("Autres");
            makers[maker].byCat[cat.trim()].push_back (t);
        }
        if (! makers.empty())
        {
            menu.addSeparator();
            for (auto& [maker, m] : makers)
            {
                juce::PopupMenu sub;
                size_t total = 0;
                for (auto& [cat, list] : m.byCat) total += list.size();
                // peu de plugins : liste à plat ; beaucoup (Waves…) : sous-dossiers par catégorie
                const bool nest = total > 8 && m.byCat.size() > 1;
                for (auto& [cat, list] : m.byCat)
                {
                    juce::PopupMenu catMenu;
                    juce::PopupMenu& target = nest ? catMenu : sub;
                    for (auto& t : list)
                    {
                        outList.add (t);
                        target.addItem (firstId + outList.size() - 1, t.name + "  (" + t.pluginFormatName + ")");
                    }
                    if (nest) sub.addSubMenu (cat + "  (" + juce::String ((int) list.size()) + ")", catMenu);
                }
                menu.addSubMenu (maker, sub);
            }
        }
        else
        {
            menu.addSeparator();
            menu.addItem (-1, BAL_TR ("(Aucun plugin tiers : Réglages > Plugins pour scanner)"), false);
        }
        return menu;
    }

    bool PluginManager::findDescription (const juce::String& identifier, juce::PluginDescription& out) const
    {
        for (auto& d : getAllPlugins())
            if (d.createIdentifierString() == identifier || d.fileOrIdentifier == identifier)
            {
                out = d;
                return true;
            }
        return false;
    }

    bool PluginManager::shouldSandboxByDefault (const juce::PluginDescription& d) const
    {
        return ! InternalPlugins::isInternal (d) && sandboxThirdPartyByDefault;
    }

    std::unique_ptr<PluginRunner> PluginManager::createRunner (const juce::PluginDescription& desc, bool sandbox,
                                                               int requestedChannels, double sr, int block,
                                                               juce::String& error)
    {
        if (sandbox)
        {
            auto r = std::make_unique<SandboxRunner> (desc, requestedChannels);
            if (! r->start (sr, block, error)) return {};
            return r;
        }
        auto p = instantiatePlugin (formatManager, desc, sr, block, error);
        if (p == nullptr) return {};
        auto r = std::make_unique<InProcessRunner> (std::move (p), requestedChannels);
        r->prepare (sr, block);
        return r;
    }
}
