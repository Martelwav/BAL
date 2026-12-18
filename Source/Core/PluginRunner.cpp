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
            g.drawText (flash > 0 ? BAL_TR ("Mode LIVE : édition verrouillée — déverrouillez avec le cadenas de BAL")
                                  : BAL_TR ("MODE LIVE — lecture seule"), band, juce::Justification::centred);
        }
        void mouseDown (const juce::MouseEvent&) override { flash = 12; repaint(); }
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override {}
    private:
        void timerCallback() override
        {
            const bool on = editLocked.load();
            if (on != isVisible()) setVisible (on);
            if (auto* c = window.getContentComponent())
            {
                const auto b = c->getBoundsInParent().withTrimmedTop (PluginWindow::pinBarHeight);   // la barre d'épinglage reste utilisable
                if (getBounds() != b) setBounds (b);
            }
            if (on) toFront (false);
            if (flash > 0 && --flash == 0) repaint();
        }
        PluginWindow& window;
        int flash = 0;
    };

    //==========================================================================
    /** Barre fine en haut de la fenêtre : bouton « Épingler ». */
    class PluginWindow::PinBar : public juce::Component
    {
    public:
        explicit PinBar (PluginWindow& w) : window (w) { setMouseCursor (juce::MouseCursor::PointingHandCursor); }
        void paint (juce::Graphics& g) override
        {
            const bool on = window.isPinned();
            g.fillAll (on ? juce::Colour (0xff3a2f10) : juce::Colour (0xff14171c));
            auto r = getLocalBounds().reduced (6, 3);
            auto btn = r.removeFromLeft (124).toFloat();
            g.setColour (on ? juce::Colour (0xfff2b53a) : juce::Colour (0xff2a3242).brighter (isMouseOver() ? 0.3f : 0.0f));
            g.fillRoundedRectangle (btn, 4.0f);
            // punaise
            auto ic = btn.removeFromLeft (22.0f).reduced (5.0f, 3.0f);
            g.setColour (on ? juce::Colours::black : juce::Colours::white);
            g.fillEllipse (ic.getX() + 1.0f, ic.getY(), ic.getWidth() - 2.0f, ic.getWidth() - 2.0f);
            g.drawLine (ic.getCentreX(), ic.getY() + ic.getWidth() - 2.0f, ic.getCentreX(), ic.getBottom(), 1.6f);
            g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
            g.drawText (on ? BAL_TR ("ÉPINGLÉE") : BAL_TR ("ÉPINGLER"), btn, juce::Justification::centredLeft);
            g.setColour (on ? juce::Colour (0xfff2b53a) : juce::Colour (0xff8b95a7));
            g.setFont (juce::FontOptions (11.0f));
            g.drawText (on ? BAL_TR ("position verrouillée · toujours visible, même BAL réduit") : BAL_TR ("verrouiller la position et garder la fenêtre visible"),
                        r.withTrimmedLeft (8), juce::Justification::centredLeft, true);
        }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (e.mouseWasClicked() && e.x < 132) window.setPinned (! window.isPinned());
        }
        void mouseEnter (const juce::MouseEvent&) override { repaint(); }
        void mouseExit (const juce::MouseEvent&) override  { repaint(); }
    private:
        PluginWindow& window;
    };

    /** Contenu : barre d'épinglage + éditeur du plugin (la fenêtre suit la taille de l'éditeur). */
    class PluginWindow::Content : public juce::Component
    {
    public:
        Content (PluginWindow& w, juce::AudioProcessorEditor* ed) : bar (w), editor (ed)
        {
            addAndMakeVisible (bar);
            addAndMakeVisible (*editor);
            fit();
        }
        ~Content() override { editor.reset(); }
        /** Remplace l'éditeur (vue générique provisoire -> vraie interface du plugin). */
        void setEditor (juce::AudioProcessorEditor* ed)
        {
            if (editor != nullptr) removeChildComponent (editor.get());
            editor.reset();                 // l'ancienne vue d'abord : certains plugins n'acceptent qu'une vue à la fois
            editor.reset (ed);
            addAndMakeVisible (*editor);
            fit();
        }
        bool isGeneric() const { return dynamic_cast<juce::GenericAudioProcessorEditor*> (editor.get()) != nullptr; }
        void fit()
        {
            const juce::ScopedValueSetter<bool> svs (fitting, true);
            setSize (juce::jmax (300, editor->getWidth()), editor->getHeight() + pinBarHeight);
            layout();
        }
        void layout()
        {
            bar.setBounds (0, 0, getWidth(), pinBarHeight);
            editor->setTopLeftPosition (0, pinBarHeight);
        }
        void resized() override
        {
            layout();
            if (! fitting && editor->isResizable())
                editor->setSize (getWidth(), juce::jmax (20, getHeight() - pinBarHeight));
        }
        void childBoundsChanged (juce::Component* c) override
        {
            if (c == editor.get() && ! fitting) fit();   // l'éditeur change de taille lui-même
        }
        PinBar bar;
        std::unique_ptr<juce::AudioProcessorEditor> editor;
        bool fitting = false;
    };

    PluginWindow::PluginWindow (const juce::String& title, juce::AudioProcessor& p, std::function<void()> onClose,
                                const juce::String& placement, std::function<void (const juce::String&)> onPlacementChanged)
        : DocumentWindow (title, juce::Colour (0xff1c1f24), DocumentWindow::closeButton | DocumentWindow::minimiseButton),
          closeCallback (std::move (onClose)), placementChanged (std::move (onPlacementChanged))
    {
        setUsingNativeTitleBar (true);
        juce::AudioProcessorEditor* ed = p.hasEditor() ? p.createEditorIfNeeded() : nullptr;
        // Le plugin a une interface mais refuse d'en créer une maintenant (souvent : son ancienne vue n'est
        // pas encore détruite, un seul IPlugView à la fois). Vue des paramètres en attendant, puis on
        // redemande sa vraie interface quelques fois au lieu de rester bloqué sur la vue générique.
        const bool retry = ed == nullptr && p.hasEditor();
        if (ed == nullptr)
            ed = new juce::GenericAudioProcessorEditor (p);
        processor = &p;
        const bool resizable = ed->isResizable();
        setContentOwned (new Content (*this, ed), true);
        setResizable (resizable, false);
        setAlwaysOnTop (keepOnTop.load());

        // place mémorisée (si l'écran existe toujours), sinon à côté de la fenêtre principale
        const auto parts = juce::StringArray::fromTokens (placement, ",", "");
        juce::Point<int> saved;
        bool hasSaved = false;
        if (parts.size() >= 3)
        {
            saved = { parts[1].getIntValue(), parts[2].getIntValue() };
            for (auto& d : juce::Desktop::getInstance().getDisplays().displays)
                if (d.userArea.contains (saved.translated (40, 10))) hasSaved = true;
        }
        if (hasSaved)
            setTopLeftPosition (saved);
        else if (auto* main = juce::TopLevelWindow::getActiveTopLevelWindow())
        {
            auto area = juce::Desktop::getInstance().getDisplays().getDisplayForRect (main->getScreenBounds())->userArea;
            auto b = getBounds().withCentre (main->getScreenBounds().getCentre()).translated (40, 20);
            setBounds (b.constrainedWithin (area));
        }
        else centreWithSize (getWidth(), getHeight());
        setVisible (true);
        if (retry) retryRealEditor (12);
        lockOverlay = std::make_unique<LockOverlay> (*this);
        Component::addChildComponent (*lockOverlay);
        if (hasSaved && parts[0] == "1") setPinned (true);
        bringToFront();
        toFront (true);
    }

    void PluginWindow::retryRealEditor (int attemptsLeft)
    {
        juce::Component::SafePointer<PluginWindow> safe (this);
        juce::Timer::callAfterDelay (250, [safe, attemptsLeft]
        {
            if (safe == nullptr || safe->processor == nullptr) return;
            auto* c = dynamic_cast<Content*> (safe->getContentComponent());
            if (c == nullptr || ! c->isGeneric()) return;
            if (auto* ed = safe->processor->createEditorIfNeeded())
            {
                c->setEditor (ed);
                safe->setResizable (ed->isResizable(), false);
                return;
            }
            if (attemptsLeft > 1) safe->retryRealEditor (attemptsLeft - 1);
        });
    }

    void PluginWindow::setPinned (bool shouldPin)
    {
        pinned = shouldPin;
        pinnedPos = getPosition();
        setAlwaysOnTop (pinned || keepOnTop.load());
        if (auto* c = dynamic_cast<Content*> (getContentComponent())) c->bar.repaint();
        reportPlacement();
    }

    juce::String PluginWindow::getPlacement() const
    {
        return juce::String (pinned ? 1 : 0) + "," + juce::String (getX()) + "," + juce::String (getY());
    }

    void PluginWindow::reportPlacement()
    {
        if (placementChanged) placementChanged (getPlacement());
    }

    void PluginWindow::moved()
    {
        DocumentWindow::moved();
        if (pinned && getPosition() != pinnedPos)
        {
            // épinglée : la fenêtre reprend sa place dès qu'on la lâche
            juce::Component::SafePointer<PluginWindow> safe (this);
            juce::Timer::callAfterDelay (120, [safe]
            {
                if (safe != nullptr && safe->pinned && safe->getPosition() != safe->pinnedPos && ! juce::Desktop::getInstance().getMainMouseSource().isDragging())
                    safe->setTopLeftPosition (safe->pinnedPos);
            });
            return;
        }
        reportPlacement();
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
            juce::Timer::callAfterDelay (350, [safe] { if (safe != nullptr && ! keepOnTop.load() && ! safe->pinned) safe->setAlwaysOnTop (false); });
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
            if (p == nullptr) error = BAL_TR ("Plugin interne inconnu : ") + desc.name;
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
                                                     [this, alive = std::weak_ptr<int> (aliveToken)] { if (alive.lock()) window.reset(); },
                                                     placement,
                                                     [this, alive = std::weak_ptr<int> (aliveToken)] (const juce::String& p) { if (alive.lock()) placement = p; });
        else
            window->bringToFront();
    }
}
