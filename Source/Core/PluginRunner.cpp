#include "PluginRunner.h"
#include "../Plugins/InternalPlugins.h"
#include "../Sandbox/IpcSemaphore.h"

namespace bal
{
    thread_local bool InProcessRunner::settingFromHost = false;

    //==========================================================================
    /** Voile posé sur l'éditeur en mode LIVE : bloque la souris et le rappelle par un message. */
    class PluginWindow::LockOverlay : public juce::Component, private juce::Timer
    {
    public:
        explicit LockOverlay (PluginWindow& w) : window (w) { startTimerHz (6); }
        void paint (juce::Graphics& g) override
        {
            g.setColour (juce::Colour (0xffe2433f).withAlpha (0.05f));
            for (int x = -getHeight(); x < getWidth(); x += 18)
                g.drawLine ((float) x, (float) getHeight(), (float) (x + getHeight()), 0.0f, 1.0f);
            auto band = getLocalBounds().removeFromTop (26).toFloat();
            g.setColour (juce::Colour (0xd02a0f0f));
            g.fillRect (band);
            g.setColour (juce::Colours::white);
            g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
            g.drawText (flash > 0 ? juce::String::fromUTF8 ("Mode LIVE : édition verrouillée — déverrouillez avec le cadenas de BAL")
                                  : juce::String::fromUTF8 ("MODE LIVE — lecture seule"), band, juce::Justification::centred);
        }
        void mouseDown (const juce::MouseEvent&) override { flash = 12; repaint(); }
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override {}
    private:
        void timerCallback() override
        {
            const bool on = editLocked.load();
            if (on != isVisible()) setVisible (on);
            if (auto* c = window.getContentComponent())
                if (getBounds() != c->getBoundsInParent()) setBounds (c->getBoundsInParent());
            if (on) toFront (false);
            if (flash > 0 && --flash == 0) repaint();
        }
        PluginWindow& window;
        int flash = 0;
    };

    PluginWindow::PluginWindow (const juce::String& title, juce::AudioProcessor& p, std::function<void()> onClose)
        : DocumentWindow (title, juce::Colour (0xff1c1f24), DocumentWindow::closeButton | DocumentWindow::minimiseButton),
          closeCallback (std::move (onClose))
    {
        setUsingNativeTitleBar (true);
        juce::AudioProcessorEditor* ed = p.hasEditor() ? p.createEditorIfNeeded() : nullptr;
        if (ed == nullptr)
            ed = new juce::GenericAudioProcessorEditor (p);
        setContentOwned (ed, true);
        setResizable (ed->isResizable(), false);
        setAlwaysOnTop (keepOnTop.load());
        // à côté de la fenêtre principale, pas au milieu de l'écran (et toujours visible)
        if (auto* main = juce::TopLevelWindow::getActiveTopLevelWindow())
        {
            auto area = juce::Desktop::getInstance().getDisplays().getDisplayForRect (main->getScreenBounds())->userArea;
            auto b = getBounds().withCentre (main->getScreenBounds().getCentre()).translated (40, 20);
            setBounds (b.constrainedWithin (area));
        }
        else centreWithSize (getWidth(), getHeight());
        setVisible (true);
        lockOverlay = std::make_unique<LockOverlay> (*this);
        Component::addChildComponent (*lockOverlay);
        bringToFront();
        toFront (true);
    }

    PluginWindow::~PluginWindow()
    {
        lockOverlay.reset();
        clearContentComponent();
    }

    void PluginWindow::bringToFront()
    {
        setVisible (true);
        if (isMinimised()) setMinimised (false);
        toFront (true);
        IpcSemaphore::forceForeground (getWindowHandle());
        if (! keepOnTop.load())
        {
            // impulsion « au premier plan » : passe devant BAL même si le clic a rendu le focus à BAL
            setAlwaysOnTop (true);
            juce::Component::SafePointer<PluginWindow> safe (this);
            juce::Timer::callAfterDelay (350, [safe] { if (safe != nullptr && ! keepOnTop.load()) safe->setAlwaysOnTop (false); });
        }
    }

    void PluginWindow::closeButtonPressed()
    {
        if (closeCallback)
            juce::MessageManager::callAsync ([cb = closeCallback] { cb(); });
    }

    //==========================================================================
    void negotiateLayout (juce::AudioProcessor& p, int requested)
    {
        requested = juce::jlimit (1, maxPluginChannels, requested);
        const auto set = requested == 1 ? juce::AudioChannelSet::mono()
                       : requested == 2 ? juce::AudioChannelSet::stereo()
                                        : juce::AudioChannelSet::discreteChannels (requested);

        auto layout = p.getBusesLayout();
        if (layout.inputBuses.size() > 0)  layout.inputBuses.getReference (0) = set;
        if (layout.outputBuses.size() > 0) layout.outputBuses.getReference (0) = set;

        // On désactive les bus auxiliaires (sidechain) qui ne sont pas alimentés.
        for (int i = 1; i < layout.inputBuses.size(); ++i)  layout.inputBuses.getReference (i) = juce::AudioChannelSet::disabled();
        for (int i = 1; i < layout.outputBuses.size(); ++i) layout.outputBuses.getReference (i) = juce::AudioChannelSet::disabled();

        if (p.checkBusesLayoutSupported (layout))
        {
            p.setBusesLayout (layout);
            return;
        }

        // Variante : bus principaux seulement, sidechain laissé tel quel
        auto layout2 = p.getBusesLayout();
        if (layout2.inputBuses.size() > 0)  layout2.inputBuses.getReference (0) = set;
        if (layout2.outputBuses.size() > 0) layout2.outputBuses.getReference (0) = set;
        if (p.checkBusesLayoutSupported (layout2))
            p.setBusesLayout (layout2);
        // sinon : configuration par défaut du plugin, le slot gère le mapping (dual mono, somme, etc.)
    }

    std::unique_ptr<juce::AudioProcessor> instantiatePlugin (juce::AudioPluginFormatManager& fm,
                                                             const juce::PluginDescription& desc,
                                                             double sampleRate, int blockSize,
                                                             juce::String& error)
    {
        if (InternalPlugins::isInternal (desc))
        {
            auto p = InternalPlugins::create (desc.name);
            if (p == nullptr) error = "Plugin interne inconnu : " + desc.name;
            return p;
        }
        auto inst = fm.createPluginInstance (desc, sampleRate, blockSize, error);
        return std::unique_ptr<juce::AudioProcessor> (inst.release());
    }

    //==========================================================================
    InProcessRunner::InProcessRunner (std::unique_ptr<juce::AudioProcessor> p, int requestedChannels)
        : proc (std::move (p))
    {
        negotiateLayout (*proc, requestedChannels);
        proc->addListener (this);
    }

    InProcessRunner::~InProcessRunner()
    {
        window.reset();
        proc->removeListener (this);
        if (prepared) proc->releaseResources();
    }

    void InProcessRunner::prepare (double sr, int block)
    {
        const int ch = juce::jmax (proc->getTotalNumInputChannels(), proc->getTotalNumOutputChannels());
        scratch.setSize (juce::jmax (1, ch), block);
        proc->setRateAndBufferSizeDetails (sr, block);
        proc->prepareToPlay (sr, block);
        prepared = true;
    }

    bool InProcessRunner::process (float* const* data, int numChannels, int numSamples, juce::MidiBuffer& midi)
    {
        juce::AudioBuffer<float> buf (data, numChannels, numSamples);
        if (proc->isSuspended())
            return false;
        const juce::ScopedLock sl (proc->getCallbackLock());
        proc->processBlock (buf, midi);
        return true;
    }

    int InProcessRunner::getNumParameters() const               { return proc->getParameters().size(); }

    juce::String InProcessRunner::getParameterName (int i) const
    {
        if (auto* p = proc->getParameters()[i]) return p->getName (64);
        return {};
    }

    float InProcessRunner::getParameterValue (int i) const
    {
        if (auto* p = proc->getParameters()[i]) return p->getValue();
        return 0.0f;
    }

    juce::String InProcessRunner::getParameterText (int i) const
    {
        if (auto* p = proc->getParameters()[i])
        {
            const auto txt = p->getCurrentValueAsText(), lab = p->getLabel();
            return (lab.isEmpty() || txt.containsIgnoreCase (lab) ? txt : txt + " " + lab).trim();
        }
        return {};
    }

    juce::String InProcessRunner::getParameterTextFor (int i, float v) const
    {
        if (auto* p = proc->getParameters()[i])
        {
            const auto txt = p->getText (v, 32), lab = p->getLabel();
            return (lab.isEmpty() || txt.containsIgnoreCase (lab) ? txt : txt + " " + lab).trim();
        }
        return {};
    }

    void InProcessRunner::setParameterValue (int i, float v)
    {
        if (auto* p = proc->getParameters()[i])
        {
            settingFromHost = true;
            p->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, v));
            settingFromHost = false;
        }
    }

    int InProcessRunner::getLastTouchedParameter (uint32_t& counter) const
    {
        counter = touchCounter.load();
        return lastTouched.load();
    }

    void InProcessRunner::audioProcessorParameterChanged (juce::AudioProcessor*, int index, float value)
    {
        if (settingFromHost) return;
        lastTouched.store (index);
        touchCounter.fetch_add (1);
        pushUserEvent (this, index, value);   // enregistrable par l'automation (REC)
    }

    void InProcessRunner::audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index)
    {
        lastTouched.store (index);
        touchCounter.fetch_add (1);
    }

    juce::MemoryBlock InProcessRunner::getState()
    {
        juce::MemoryBlock mb;
        proc->getStateInformation (mb);
        return mb;
    }

    void InProcessRunner::setState (const juce::MemoryBlock& mb)
    {
        if (mb.getSize() > 0)
        {
            settingFromHost = true;
            proc->setStateInformation (mb.getData(), (int) mb.getSize());
            settingFromHost = false;
        }
    }

    void InProcessRunner::showEditor (bool show)
    {
        JUCE_ASSERT_MESSAGE_THREAD
        if (! show) { window.reset(); return; }
        if (window == nullptr)
            window = std::make_unique<PluginWindow> (proc->getName(), *proc,
                                                     [this, alive = std::weak_ptr<int> (aliveToken)] { if (alive.lock()) window.reset(); });
        else
            window->bringToFront();
    }
}
