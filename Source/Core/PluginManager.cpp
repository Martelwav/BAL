#include "PluginManager.h"
#include "../Plugins/InternalPlugins.h"
#include "../Sandbox/SandboxRunner.h"

namespace bal
{
    //==========================================================================
    class PluginManager::OutOfProcessScanner : public juce::KnownPluginList::CustomScanner
    {
    public:
        bool findPluginTypesFor (juce::AudioPluginFormat& format,
                                 juce::OwnedArray<juce::PluginDescription>& result,
                                 const juce::String& fileOrIdentifier) override
        {
            const std::lock_guard<std::mutex> lg (mutex);
            for (int attempt = 0; attempt < 2; ++attempt)
            {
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
                auto r = proc->request (req, isSlowShellPlugin (fileOrIdentifier) ? 30 * 60 * 1000 : 3 * 60 * 1000);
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

        void scanFinished() override { const std::lock_guard<std::mutex> lg (mutex); proc.reset(); }

    private:
        std::mutex mutex;
        std::unique_ptr<SandboxProcess> proc;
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

        std::map<juce::String, juce::PopupMenu> makers;
        auto types = knownPlugins.getTypes();
        std::sort (types.begin(), types.end(), [] (auto& a, auto& b) { return a.name.compareIgnoreCase (b.name) < 0; });
        for (auto& t : types)
        {
            outList.add (t);
            const auto maker = t.manufacturerName.isEmpty() ? juce::String (BAL_TR ("Autres")) : t.manufacturerName;
            makers[maker].addItem (firstId + outList.size() - 1, t.name + "  (" + t.pluginFormatName + ")");
        }
        if (! makers.empty())
        {
            menu.addSeparator();
            for (auto& [maker, sub] : makers) menu.addSubMenu (maker, sub);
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
