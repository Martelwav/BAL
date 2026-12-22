#include "../BalBranding.h"
#include "PresetDialogs.h"
#include "SlotStrip.h"
#include "PluginSearch.h"
#include "../Plugins/InternalPlugins.h"

namespace bal::ui
{
    //==========================================================================
    /** Matrice de routing entrées / sorties d'un slot. */
    class RoutingEditor : public juce::Component
    {
    public:
        RoutingEditor (std::shared_ptr<Rack> r, std::shared_ptr<PluginSlot> s) : rack (std::move (r)), slot (std::move (s))
        {
            routing = slot->routing;
            addAndMakeVisible (autoBtn);
            addAndMakeVisible (applyBtn);
            autoBtn.onClick = [this]
            {
                slot->routingMode = PluginSlot::RoutingMode::automatic;
                slot->computeAutoRouting (rack->getNumChannels());
                routing = slot->routing;
                repaint();
            };
            applyBtn.onClick = [this] { slot->setCustomRouting (routing); repaint(); };
            setSize (juce::jmax (420, 160 + (rack->getNumChannels() + 2) * cell), 80 + rowsTotal() * cell + 60);
        }

        int rowsTotal() const
        {
            int n = 0;
            for (size_t k = 0; k < routing.size() && slot->getRunner ((int) k) != nullptr; ++k)
                n += 2 + juce::jmin (maxPluginChannels, slot->getRunner ((int) k)->getNumInputs())
                       + juce::jmin (maxPluginChannels, slot->getRunner ((int) k)->getNumOutputs());
            return n;
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (col::bg);
            g.setColour (col::text);
            g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
            g.drawText ("Routing : " + slot->getName() + (slot->routingMode == PluginSlot::RoutingMode::automatic ? BAL_TR ("  (auto)") : BAL_TR ("  (personnalisé)")),
                        10, 8, getWidth() - 20, 20, juce::Justification::left);
            g.setFont (11.0f);
            const int R = rack->getNumChannels();
            int y = 40;
            cells.clear();
            for (size_t k = 0; k < routing.size(); ++k)
            {
                auto* run = slot->getRunner ((int) k);
                if (run == nullptr) break;   // plugin rechargé avec moins d'instances pendant que cette fenêtre est ouverte
                const int in = juce::jmin (maxPluginChannels, run->getNumInputs()), out = juce::jmin (maxPluginChannels, run->getNumOutputs());
                g.setColour (col::accent);
                g.drawText (routing.size() > 1 ? "Instance " + juce::String ((int) k + 1) + " (dual mono)" : juce::String ("Plugin"), 10, y, 200, cell, juce::Justification::left);
                // en-têtes de colonnes
                for (int c = 0; c < R; ++c) g.drawText ("Ch" + juce::String (c + 1), 150 + c * cell, y, cell, cell, juce::Justification::centred);
                g.drawText (juce::String ("L+R"), 150 + R * cell, y, cell, cell, juce::Justification::centred);
                y += cell;
                for (int i = 0; i < in; ++i, y += cell)
                {
                    g.setColour (col::dim);
                    g.drawText (BAL_TR ("Entrée plugin ") + juce::String (i + 1) + " <-", 10, y, 140, cell, juce::Justification::left);
                    for (int c = 0; c <= R; ++c)
                    {
                        const int value = c == R ? PluginSlot::sumOfAll : c;
                        drawCell (g, { 150 + c * cell, y, cell, cell }, routing[k].inMap[(size_t) i] == value);
                        cells.push_back ({ { 150 + c * cell, y, cell, cell }, (int) k, true, i, value });
                    }
                }
                for (int j = 0; j < out; ++j, y += cell)
                {
                    g.setColour (col::dim);
                    g.drawText (BAL_TR ("Sortie plugin ") + juce::String (j + 1) + " ->", 10, y, 140, cell, juce::Justification::left);
                    for (int c = 0; c < R; ++c)
                    {
                        drawCell (g, { 150 + c * cell, y, cell, cell }, (routing[k].outMask[(size_t) j] >> c) & 1u);
                        cells.push_back ({ { 150 + c * cell, y, cell, cell }, (int) k, false, j, c });
                    }
                }
                y += cell;
            }
            g.setColour (col::dim);
            g.drawFittedText (BAL_TR ("Entrées : un seul canal source (ou la somme mono). Sorties : plusieurs canaux possibles ; ") +
                              BAL_TR ("un canal non routé reste sec. Les canaux recevant plusieurs sorties sont moyennés."),
                              10, getHeight() - 56, getWidth() - 20, 22, juce::Justification::left, 2);
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            for (auto& c : cells)
                if (c.area.contains (e.getPosition()))
                {
                    auto& rt = routing[(size_t) c.instance];
                    if (c.isInput)
                        rt.inMap[(size_t) c.row] = rt.inMap[(size_t) c.row] == c.value ? PluginSlot::none : c.value;
                    else
                        rt.outMask[(size_t) c.row] ^= (1u << c.value);
                    repaint();
                    return;
                }
        }

        void resized() override
        {
            auto r = getLocalBounds().removeFromBottom (30).reduced (10, 3);
            applyBtn.setBounds (r.removeFromRight (110));
            r.removeFromRight (8);
            autoBtn.setBounds (r.removeFromRight (110));
        }

    private:
        void drawCell (juce::Graphics& g, juce::Rectangle<int> r, bool on)
        {
            auto rr = r.reduced (4).toFloat();
            g.setColour (on ? col::accent : col::panel2);
            g.fillRoundedRectangle (rr, 3.0f);
            g.setColour (col::line);
            g.drawRoundedRectangle (rr, 3.0f, 1.0f);
        }

        struct Cell { juce::Rectangle<int> area; int instance; bool isInput; int row; int value; };
        static constexpr int cell = 26;
        std::shared_ptr<Rack> rack;
        std::shared_ptr<PluginSlot> slot;
        std::vector<PluginSlot::Routing> routing;
        std::vector<Cell> cells;
        juce::TextButton autoBtn { "Auto" }, applyBtn { BAL_TR ("Appliquer") };
    };

    //==========================================================================
    /** Liste des paramètres d'un plugin, avec learn MIDI/OSC et automation. */
    class ParamsComponent : public juce::Component,
                            private juce::ListBoxModel,
                            private juce::Timer
    {
    public:
        ParamsComponent (Session& s, std::shared_ptr<PluginSlot> sl) : session (s), slot (std::move (sl))
        {
            addAndMakeVisible (filter);
            filter.setTextToShowWhenEmpty (BAL_TR ("Filtrer…"), col::dim);
            filter.onTextChange = [this] { rebuild(); };
            addAndMakeVisible (learnLast);
            learnLast.onClick = [this]
            {
                auto* r = slot->getRunner();
                juce::uint32 counter = 0;
                const int idx = r != nullptr ? r->getLastTouchedParameter (counter) : -1;
                if (idx < 0) { learnLast.setButtonText (BAL_TR ("Touchez d'abord un réglage dans l'éditeur du plugin")); return; }
                ControlTarget t; t.type = ControlTarget::Type::slotParam; t.slotId = slot->getId(); t.param = idx;
                session.control->startLearn (t);
                LearnHighlight::show (&learnLast, session);
            };
            addAndMakeVisible (list);
            list.setModel (this);
            list.setRowHeight (26);
            rebuild();
            setSize (520, 560);
            startTimerHz (10);
        }

        void rebuild()
        {
            indices.clear();
            const auto f = filter.getText().trim();
            for (int i = 0; i < slot->getNumParameters(); ++i)
                if (f.isEmpty() || slot->getParameterName (i).containsIgnoreCase (f)) indices.push_back (i);
            list.updateContent();
            list.repaint();
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (8);
            auto top = r.removeFromTop (28);
            learnLast.setBounds (top.removeFromRight (300));
            top.removeFromRight (6);
            filter.setBounds (top);
            r.removeFromTop (6);
            list.setBounds (r);
        }

        void paint (juce::Graphics& g) override { g.fillAll (col::bg); }

    private:
        int getNumRows() override { return (int) indices.size(); }
        void paintListBoxItem (int, juce::Graphics&, int, int, bool) override {}

        class Row : public juce::Component
        {
        public:
            Row (ParamsComponent& o) : owner (o), slider (o.session)
            {
                slider.setSliderStyle (juce::Slider::LinearHorizontal);
                slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
                slider.setRange (0.0, 1.0);
                slider.onValueChange = [this]
                {
                    if (updating) return;
                    owner.session.setTargetValue (slider.target, (float) slider.getValue(), Session::ChangeSource::ui);
                };
                addAndMakeVisible (slider);
                name.setFont (12.0f);
                addAndMakeVisible (name);
                value.setFont (11.0f);
                value.setColour (juce::Label::textColourId, col::dim);
                addAndMakeVisible (value);
            }
            void setIndex (int i)
            {
                index = i;
                slider.target.type = ControlTarget::Type::slotParam;
                slider.target.slotId = owner.slot->getId();
                slider.target.param = i;
                name.setText (owner.slot->getParameterName (i), juce::dontSendNotification);
                update();
            }
            void update()
            {
                if (index < 0) return;
                updating = true;
                if (! slider.isMouseButtonDown()) slider.setValue (owner.slot->getParameterValue (index), juce::dontSendNotification);
                value.setText (owner.slot->getParameterText (index), juce::dontSendNotification);
                updating = false;
                slider.repaint();
            }
            void resized() override
            {
                auto r = getLocalBounds().reduced (4, 2);
                name.setBounds (r.removeFromLeft (180));
                value.setBounds (r.removeFromRight (90));
                slider.setBounds (r);
            }
            ParamsComponent& owner;
            TargetSlider slider;
            juce::Label name, value;
            int index = -1;
            bool updating = false;
        };

        juce::Component* refreshComponentForRow (int row, bool, juce::Component* existing) override
        {
            auto* r = dynamic_cast<Row*> (existing);
            if (row >= (int) indices.size()) { delete existing; return nullptr; }
            if (r == nullptr) { delete existing; r = new Row (*this); }
            r->setIndex (indices[(size_t) row]);
            return r;
        }

        void timerCallback() override
        {
            for (int i = 0; i < list.getNumRowsOnScreen() + 2; ++i)
                if (auto* r = dynamic_cast<Row*> (list.getComponentForRowNumber (list.getRowContainingPosition (0, 0) + i)))
                    r->update();
            juce::uint32 c = 0;
            if (auto* run = slot->getRunner())
            {
                const int idx = run->getLastTouchedParameter (c);
                if (idx >= 0) learnLast.setButtonText (BAL_TR ("Learn dernier touché : ") + slot->getParameterName (idx));
            }
        }

        Session& session;
        std::shared_ptr<PluginSlot> slot;
        juce::TextEditor filter;
        juce::TextButton learnLast { BAL_TR ("Learn : dernier réglage touché dans l'éditeur") };
        juce::ListBox list;
        std::vector<int> indices;
    };

    //==========================================================================
    SlotStrip::SlotStrip (Session& s, std::shared_ptr<Rack> r, std::shared_ptr<PluginSlot> sl)
        : session (s), rack (std::move (r)), slot (std::move (sl)),
          bypassBtn (s, "BYP"), muteBtn (s, "MUTE"), soloBtn (s, "SOLO"),
          inGain (s), outGain (s), mix (s)
    {
        auto setupBtn = [&] (TargetButton& b, juce::Colour c, ControlTarget::Type type, std::atomic<bool>& flag)
        {
            styleToggle (b, c);
            b.target.type = type; b.target.slotId = slot->getId();
            b.onClick = [this, &b] { session.setTargetValue (b.target, b.getToggleState() ? 1.0f : 0.0f, Session::ChangeSource::ui); };
            b.setToggleState (flag.load(), juce::dontSendNotification);
            addAndMakeVisible (b);
        };
        setupBtn (bypassBtn, col::yellow, ControlTarget::Type::slotBypass, slot->bypass);
        setupBtn (muteBtn, col::red, ControlTarget::Type::slotMute, slot->mute);
        setupBtn (soloBtn, col::green, ControlTarget::Type::slotSolo, slot->solo);

        auto setupKnob = [&] (TargetSlider& k, juce::Label& l, const juce::String& text, ControlTarget::Type type, double lo, double hi, double def, const juce::String& suffix)
        {
            k.target.type = type; k.target.slotId = slot->getId();
            k.setRange (lo, hi, 0.1);
            k.setTextValueSuffix (suffix);
            k.setDoubleClickReturnValue (true, def);
            k.onValueChange = [this, &k, type]
            {
                const float v = (float) k.getValue();
                const float norm = type == ControlTarget::Type::slotMix ? v / 100.0f : ControlTarget::gainDbToNorm (v);
                session.setTargetValue (k.target, norm, Session::ChangeSource::ui);
            };
            addAndMakeVisible (k);
            l.setText (text, juce::dontSendNotification);
            l.setFont (uiFont (10.5f, true));
            l.setColour (juce::Label::textColourId, col::dim);
            l.setJustificationType (juce::Justification::centred);
            addAndMakeVisible (l);
        };
        setupKnob (inGain, inLbl, BAL_TR ("GAIN ENTRÉE"), ControlTarget::Type::slotInGain, -60, 12, 0, " dB");
        setupKnob (outGain, outLbl, BAL_TR ("GAIN SORTIE"), ControlTarget::Type::slotOutGain, -60, 12, 0, " dB");
        setupKnob (mix, mixLbl, "DRY / WET", ControlTarget::Type::slotMix, 0, 100, 100, " %");
        inGain.setTooltip (BAL_TR ("Gain avant le plugin  ·  double-clic : 0 dB  ·  clic droit : MIDI / OSC learn"));
        outGain.setTooltip (BAL_TR ("Gain après le plugin  ·  double-clic : 0 dB  ·  clic droit : learn"));
        mix.setTooltip (BAL_TR ("Mélange signal direct / traité (100 % = plugin seul)  ·  clic droit : learn"));
        bypassBtn.setTooltip (BAL_TR ("Bypass : le plugin est contourné (les gains restent actifs)  ·  clic droit : learn"));
        muteBtn.setTooltip (BAL_TR ("Mute : coupe le signal en sortie de ce plugin  ·  clic droit : learn"));
        soloBtn.setTooltip (BAL_TR ("Solo / isolement : seul ce plugin reste actif dans la chaîne  ·  clic droit : learn"));
        editBtn.setTooltip (BAL_TR ("Ouvrir l'interface du plugin"));
        inGain.setSkewFactorFromMidPoint (-12.0);
        outGain.setSkewFactorFromMidPoint (-12.0);

        for (auto* k : { &inGain, &outGain, &mix }) k->getProperties().set ("neon", true);
        inMeter.neon = outMeter.neon = true;
        inMeter.source = [this] { return slot->inMeter.readAndDecay (0.0f); };
        outMeter.source = [this] { return slot->outMeter.readAndDecay (0.0f); };
        addAndMakeVisible (inMeter);
        addAndMakeVisible (outMeter);

        editBtn.onClick = [this]
        {
            if (embedded != nullptr) { setEmbedded (false); return; }
            slot->showEditor (! slot->isEditorShowing());
        };
        menuBtn.onClick = [this] { showMenu(); };
        removeBtn.onClick = [this] { confirmRemove(); };
        removeBtn.iconColour = col::dim;
        addAndMakeVisible (removeBtn);
        embedNote.setJustificationType (juce::Justification::centred);
        embedNote.setFont (uiFont (13.0f));
        embedNote.setColour (juce::Label::textColourId, col::dim);
        addChildComponent (embedNote);
        addAndMakeVisible (editBtn);
        addAndMakeVisible (menuBtn);
        slot->listeners.add (this);
        refresh();
    }

    SlotStrip::~SlotStrip()
    {
        slot->listeners.remove (this);
        if (embedded != nullptr) { removeChildComponent (embedded.get()); embedded.reset(); }
    }

    void SlotStrip::pluginAboutToUnload (PluginSlot&)
    {
        // rechargement (mono / stéréo du rack…) : l'éditeur intégré ne doit pas survivre à son plugin.
        // Il est recréé juste après sur la nouvelle instance.
        if (embedded == nullptr) return;
        removeChildComponent (embedded.get());
        embedded.reset();
        juce::Component::SafePointer<SlotStrip> safe (this);
        juce::MessageManager::callAsync ([safe] { if (safe != nullptr && safe->embedWidth > 0) safe->updateEmbeddedEditor(); });
    }

    void SlotStrip::confirmRemove()
    {
        juce::Component::SafePointer<SlotStrip> safe (this);
        auto rack = this->rack; auto slot = this->slot; auto* sess = &session;
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, BAL_TR ("Retirer le plugin"),
                                            BAL_TR ("Retirer « ") + slot->getName() + BAL_TR (" » du rack « ") + rack->name + BAL_TR (" » ?\nSes réglages seront perdus (sauf dans les snapshots)."),
                                            BAL_TR ("Retirer"), BAL_TR ("Annuler"), nullptr,
                                            juce::ModalCallbackFunction::create ([safe, rack, slot, sess] (int res)
                                            {
                                                if (res == 0) return;
                                                if (safe != nullptr) safe->setEmbedded (false);
                                                sess->removePlugin (rack->getId(), slot->getId());
                                            }));
    }

    bool SlotStrip::canEmbedInRack() const
    {
        // intégration dans le rack : plugins BAL uniquement (les plugins tiers s'ouvrent dans leur fenêtre)
        return slot->isLoaded() && ! slot->isSandboxed() && InternalPlugins::isInternal (slot->getDescription());
    }

    int SlotStrip::maxEmbedWidth() const
    {
        // jamais plus large que la place visible dans le rack (sinon l'éditeur déborde et on ne peut plus le refermer)
        int avail = 900;
        for (auto* p = getParentComponent(); p != nullptr; p = p->getParentComponent())
            if (auto* vp = dynamic_cast<juce::Viewport*> (p)) { avail = vp->getMaximumVisibleWidth() - stripWidth - 40; break; }
        return juce::jlimit (300, 1400, avail);
    }

    void SlotStrip::paintOverChildren (juce::Graphics& g)
    {
        if (! slot->isSandboxed()) return;
        // plugin en sandbox : liseré jaune bien visible + étiquette
        auto r = getLocalBounds().toFloat().reduced (3.0f);
        g.setColour (col::yellow);
        g.drawRoundedRectangle (r, 9.0f, 2.5f);
        g.setColour (col::yellow.withAlpha (0.18f));
        g.drawRoundedRectangle (r.expanded (1.5f), 10.0f, 3.0f);
        const auto tag = juce::Rectangle<float> (r.getX() + 12.0f, r.getBottom() - 11.0f, 64.0f, 13.0f);
        g.setColour (col::yellow);
        g.fillRoundedRectangle (tag, 3.0f);
        g.setColour (juce::Colours::black);
        g.setFont (titleFont (10.0f));
        g.drawText ("SANDBOX", tag, juce::Justification::centred);
    }

    void SlotStrip::setEmbedded (bool shouldEmbed)
    {
        if (shouldEmbed && ! canEmbedInRack())
        {
            if (slot->isLoaded()) slot->showEditor (true);   // pas intégrable : sa propre fenêtre
            return;
        }
        embedWidth = shouldEmbed ? juce::jmax (embedWidth, 420) : 0;
        updateEmbeddedEditor();
        if (shouldEmbed && embedded != nullptr)
        {
            // largeur idéale : l'éditeur à sa taille réelle si la hauteur le permet
            const float availH = (float) juce::jmax (200, getHeight() - 28);
            const float sc = juce::jmin (1.0f, availH / (float) juce::jmax (1, embedded->getHeight()));
            embedWidth = juce::jlimit (300, maxEmbedWidth(), (int) ((float) embedded->getWidth() * sc) + 22);
            resized();
        }
        if (onWidthChanged) onWidthChanged();
    }

    void SlotStrip::updateEmbeddedEditor()
    {
        const bool want = embedWidth > 60;
        auto* proc = slot->getRunner() != nullptr ? slot->getRunner()->getLocalProcessor() : nullptr;
        if (! want || proc == nullptr)
        {
            if (embedded != nullptr) { removeChildComponent (embedded.get()); embedded.reset(); }
            embedNote.setVisible (want);
            if (want) embedNote.setText (slot->isSandboxed() ? BAL_TR ("Plugin en sandbox :\nson éditeur s'ouvre dans une fenêtre séparée (bouton Éditeur).")
                                                             : BAL_TR ("Pas d'éditeur intégrable."), juce::dontSendNotification);
            resized();
            return;
        }
        embedNote.setVisible (false);
        if (embedded == nullptr)
        {
            slot->showEditor (false);                         // un plugin n'a qu'un éditeur à la fois
            juce::AudioProcessorEditor* ed = proc->hasEditor() ? proc->createEditorIfNeeded() : nullptr;
            const bool internal = InternalPlugins::isInternal (slot->getDescription());
            if (ed != nullptr && ! internal && ! ed->isResizable())
            {
                // éditeur tiers à taille fixe : il ne s'intègre pas proprement (fenêtre native) -> fenêtre séparée
                delete ed;
                thirdPartyRefused = true;
                embedWidth = 0;
                embedNote.setVisible (false);
                slot->showEditor (true);
                resized();
                if (onWidthChanged) onWidthChanged();
                return;
            }
            const bool retry = ed == nullptr && proc->hasEditor();
            if (ed == nullptr) ed = new juce::GenericAudioProcessorEditor (*proc);
            embedded.reset (ed);
            addAndMakeVisible (*embedded);
            if (retry) retryRealEditor (12);
        }
        resized();
    }

    void SlotStrip::retryRealEditor (int attemptsLeft)
    {
        // le plugin a refusé de créer son interface (ancienne vue pas encore détruite) : on redemande
        juce::Component::SafePointer<SlotStrip> safe (this);
        juce::Timer::callAfterDelay (250, [safe, attemptsLeft]
        {
            if (safe == nullptr || safe->embedded == nullptr) return;
            if (dynamic_cast<juce::GenericAudioProcessorEditor*> (safe->embedded.get()) == nullptr) return;
            auto* proc = safe->slot->getRunner() != nullptr ? safe->slot->getRunner()->getLocalProcessor() : nullptr;
            if (proc == nullptr) return;
            if (auto* ed = proc->createEditorIfNeeded())
            {
                safe->removeChildComponent (safe->embedded.get());
                safe->embedded.reset();
                if (! InternalPlugins::isInternal (safe->slot->getDescription()) && ! ed->isResizable())
                {
                    // même règle qu'à l'ouverture : éditeur tiers à taille fixe -> fenêtre séparée
                    delete ed;
                    safe->thirdPartyRefused = true;
                    safe->embedWidth = 0;
                    safe->embedNote.setVisible (false);
                    safe->slot->showEditor (true);
                    safe->resized();
                    if (safe->onWidthChanged) safe->onWidthChanged();
                    return;
                }
                safe->embedded.reset (ed);
                safe->addAndMakeVisible (*safe->embedded);
                safe->resized();
                return;
            }
            if (attemptsLeft > 1) safe->retryRealEditor (attemptsLeft - 1);
        });
    }

    void SlotStrip::refresh()
    {
        bypassBtn.setToggleState (slot->bypass.load(), juce::dontSendNotification);
        muteBtn.setToggleState (slot->mute.load(), juce::dontSendNotification);
        soloBtn.setToggleState (slot->solo.load(), juce::dontSendNotification);
        if (! inGain.isMouseButtonDown())  inGain.setValue (slot->inGainDb.load(), juce::dontSendNotification);
        if (! outGain.isMouseButtonDown()) outGain.setValue (slot->outGainDb.load(), juce::dontSendNotification);
        if (! mix.isMouseButtonDown())     mix.setValue (slot->mix.load() * 100.0, juce::dontSendNotification);
        editBtn.setToggleState (slot->isEditorShowing() || embedded != nullptr, juce::dontSendNotification);
        inMeter.update();
        outMeter.update();

        if (slot->wasStrappedRecently()) strapTicks = 15;
        const auto st = slot->getStatus();
        juce::String txt;
        juce::Colour c = col::green;
        if (! slot->isLoaded()) { txt = BAL_TR ("INTROUVABLE"); c = col::red; }
        else if (st == RunnerStatus::crashed || st == RunnerStatus::restarting) { txt = BAL_TR ("CRASH · relance"); c = col::red; }
        else if (st == RunnerStatus::failed) { txt = BAL_TR ("HORS SERVICE"); c = col::red; }
        else if (strapTicks > 0) { txt = BAL_TR ("STRAP (signal sec)"); c = col::orange; --strapTicks; }
        else
        {
            txt = slot->isSandboxed() ? "SANDBOX" : (InternalPlugins::isInternal (slot->getDescription()) ? "BAL" : "IN-PROCESS");
            if (slot->isDualMono()) txt << BAL_TR (" · 2xMONO");

            if (auto* run = slot->getRunner()) if (run->getCrashCount() > 0) { txt << BAL_TR (" · ") << run->getCrashCount() << " crash"; c = col::orange; }
            if (slot->isSandboxed() && c == col::green) c = col::accent;
        }
        if (txt != statusText || c != statusColour) { statusText = txt; statusColour = c; repaint (headerArea()); }
        // ligne de perfs (CPU + latence du plugin)
        const float cpu = slot->cpuLoad.load();
        const int latS = slot->getLatencySamples();
        if (std::abs (cpu - shownCpu) > 0.002f || latS != shownLat) { shownCpu = cpu; shownLat = latS; repaint (perfArea); }
    }

    void SlotStrip::paint (juce::Graphics& g)
    {
        auto full = getLocalBounds().toFloat().reduced (5);
        const bool byp = slot->bypass.load(), muted = slot->mute.load();
        drawRackUnit (g, full, ! byp, dropHighlight || slot->isEditorShowing() || embedded != nullptr);
        auto r = full.withWidth ((float) stripWidth - 10.0f);

        // branche parallèle : barre de couleur en haut + badge
        const int lane = slot->lane.load();
        if (lane > 0)
        {
            const juce::Colour lc[] = { col::neonCyan, col::neonViolet, col::accent, col::green };
            g.setColour (lc[(lane - 1) & 3]);
            g.fillRoundedRectangle (r.getX() + 12.0f, r.getY() - 1.0f, r.getWidth() - 24.0f, 4.0f, 2.0f);
        }
        // états impossibles à rater
        if (muted || byp)
        {
            g.setColour ((muted ? col::red : col::yellow).withAlpha (muted ? 0.9f : 0.75f));
            g.drawRoundedRectangle (full.reduced (1.0f), 9.0f, 2.2f);
        }

        auto h = headerArea().reduced (14, 9).withTrimmedRight (26);
        g.setColour (byp ? col::dim : col::text);
        g.setFont (uiFont (15.0f, true));
        g.drawFittedText (slot->getName(), h.removeFromTop (20), juce::Justification::centredLeft, 1, 0.8f);
        g.setColour (statusColour);
        g.fillEllipse ((float) h.getX(), (float) h.getY() + 6.0f, 7.0f, 7.0f);
        g.setFont (uiFont (11.5f));
        g.drawText (statusText, h.withTrimmedLeft (11), juce::Justification::centredLeft);

        if (lane > 0 || muted || byp)
        {
            // bandeau d'état sous l'en-tête
            juce::String t = muted ? juce::String ("MUTE") : byp ? juce::String ("BYPASS") : juce::String();
            if (lane > 0) t = (t.isEmpty() ? juce::String() : t + juce::String::fromUTF8 ("  ·  ")) + BAL_TR ("BRANCHE ") + juce::String::charToString ((juce::juce_wchar) ('A' + lane - 1));
            auto band = juce::Rectangle<float> (r.getX() + 8.0f, (float) headerArea().getBottom() - 4.0f, r.getWidth() - 16.0f, 14.0f);
            g.setColour (muted ? col::red : byp ? col::yellow.darker (0.2f) : col::panel2);
            g.fillRoundedRectangle (band, 3.0f);
            g.setColour (muted || byp ? juce::Colours::black : col::text);
            g.setFont (uiFont (10.5f, true));
            g.drawText (t, band, juce::Justification::centred);
        }

        if (! perfArea.isEmpty() && slot->isLoaded())
        {
            // CPU du plugin (barre colorée) + sa latence
            auto pa = perfArea.toFloat();
            const auto lc = shownCpu > 0.5f ? col::red : shownCpu > 0.25f ? col::orange : col::green;
            g.setFont (titleFont (10.5f));
            g.setColour (col::dim);
            g.drawText ("CPU", pa.removeFromLeft (24.0f), juce::Justification::centredLeft);
            auto latTxt = shownLat > 0 ? juce::String (shownLat * 1000.0 / juce::jmax (1.0, rack->getSampleRate()), 1) + " ms" : juce::String ("0 ms");
            auto latA = pa.removeFromRight (58.0f);
            g.setColour (shownLat > 0 ? col::accent : col::dim);
            g.drawText ("LAT " + latTxt, latA, juce::Justification::centredRight);
            auto valA = pa.removeFromRight (40.0f);
            g.setColour (lc);
            g.drawText (juce::String (shownCpu * 100.0f, 1) + " %", valA, juce::Justification::centredRight);
            auto bar = pa.reduced (2.0f, 0.0f).withSizeKeepingCentre (pa.getWidth() - 4.0f, 5.0f);
            g.setColour (col::bg);
            g.fillRoundedRectangle (bar, 2.5f);
            g.setColour (lc);
            g.fillRoundedRectangle (bar.withWidth (juce::jmax (2.0f, bar.getWidth() * juce::jlimit (0.0f, 1.0f, shownCpu * 2.0f))), 2.5f);
        }

        g.setColour (col::dim);
        g.setFont (uiFont (10.0f, true));
        g.drawText (BAL_TR ("E"), inMeter.getBounds().translated (0, inMeter.getHeight() + 1).withHeight (11), juce::Justification::centred);
        g.drawText (BAL_TR ("S"), outMeter.getBounds().translated (0, outMeter.getHeight() + 1).withHeight (11), juce::Justification::centred);

        // poignée du bord droit : tirer pour intégrer l'éditeur (plugins intégrables seulement)
        if (! canEmbedInRack()) return;
        auto grip = juce::Rectangle<float> ((float) getWidth() - 14.0f, full.getCentreY() - 22.0f, 4.0f, 44.0f);
        g.setGradientFill (neonGradient (grip, isMouseOver() ? 0.9f : 0.35f));
        g.fillRoundedRectangle (grip, 2.0f);
    }

    void SlotStrip::resized()
    {
        auto all = getLocalBounds();
        if (embedWidth > 0)
        {
            auto ea = all.withTrimmedLeft (stripWidth).withTrimmedRight (16).reduced (2, 14);
            embedNote.setBounds (ea);
            if (embedded != nullptr)
            {
                if (InternalPlugins::isInternal (slot->getDescription()))
                {
                    // plugin BAL : garde ses proportions, réduit (ou légèrement agrandi) pour tenir dans la place
                    embedded->setTransform ({});
                    const float ew = (float) juce::jmax (1, embedded->getWidth()), eh = (float) juce::jmax (1, embedded->getHeight());
                    const float sc = juce::jmin (1.25f, juce::jmin ((float) ea.getWidth() / ew, (float) ea.getHeight() / eh));
                    embedded->setTopLeftPosition (0, 0);
                    embedded->setTransform (juce::AffineTransform::scale (sc).translated ((float) ea.getX(), (float) ea.getY()));
                }
                else
                {
                    // plugin tiers redimensionnable : on le redimensionne (pas de mise à l'échelle d'une fenêtre native)
                    auto b = ea;
                    if (auto* c = embedded->getConstrainer())
                    {
                        auto bb = b;
                        c->checkBounds (bb, embedded->getBounds(), ea, false, false, false, false);
                        b = bb.constrainedWithin (ea);
                    }
                    embedded->setBounds (b);
                }
            }
        }
        removeBtn.setBounds (stripWidth - 36, 10, 22, 22);
        auto r = all.withWidth (stripWidth).reduced (11, 10);
        r.removeFromTop (46);
        if (slot->lane.load() > 0 || slot->mute.load() || slot->bypass.load()) r.removeFromTop (12);
        auto buttons = r.removeFromTop (26);
        const int bw = buttons.getWidth() / 3;
        bypassBtn.setBounds (buttons.removeFromLeft (bw).reduced (1, 0));
        muteBtn.setBounds (buttons.removeFromLeft (bw).reduced (1, 0));
        soloBtn.setBounds (buttons.reduced (1, 0));
        r.removeFromTop (4);
        perfArea = r.removeFromTop (14);
        r.removeFromTop (4);

        auto bottom = r.removeFromBottom (28);
        menuBtn.setBounds (bottom.removeFromRight (30));
        bottom.removeFromRight (4);
        editBtn.setBounds (bottom);
        r.removeFromBottom (6);

        auto meters = r.removeFromRight (22);
        meters.removeFromBottom (12);
        inMeter.setBounds (meters.removeFromLeft (10));
        meters.removeFromLeft (2);
        outMeter.setBounds (meters.removeFromLeft (10));

        const int kh = r.getHeight() / 3;
        for (auto [k, l] : { std::pair<TargetSlider*, juce::Label*> { &inGain, &inLbl }, { &outGain, &outLbl }, { &mix, &mixLbl } })
        {
            auto a = r.removeFromTop (kh);
            l->setBounds (a.removeFromTop (13));
            k->setBounds (a);
        }
    }

    void SlotStrip::mouseMove (const juce::MouseEvent& e)
    {
        setMouseCursor (onEdge (e.getPosition()) ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
        repaint (getWidth() - 20, 0, 20, getHeight());
    }

    void SlotStrip::mouseDown (const juce::MouseEvent& e)
    {
        dragStarted = false;
        resizingEdge = ! e.mods.isPopupMenu() && onEdge (e.getPosition());
        dragStartWidth = embedWidth;
        if (resizingEdge) return;
        if (e.mods.isPopupMenu()) showMenu();
    }

    void SlotStrip::mouseDrag (const juce::MouseEvent& e)
    {
        if (resizingEdge)
        {
            const int w = juce::jlimit (0, maxEmbedWidth(), dragStartWidth + e.getDistanceFromDragStartX());
            const int snapped = w < 80 ? 0 : w;
            if (snapped != embedWidth)
            {
                const bool changedState = (snapped > 60) != (embedWidth > 60);
                embedWidth = snapped;
                if (changedState) updateEmbeddedEditor(); else resized();
                if (onWidthChanged) onWidthChanged();
            }
            return;
        }
        if (! dragStarted && headerArea().contains (e.getMouseDownPosition()) && e.getDistanceFromDragStart() > 6)
            if (auto* dnd = juce::DragAndDropContainer::findParentDragContainerFor (this))
            {
                dragStarted = true;
                dnd->startDragging ("slot:" + juce::String (slot->getId()), this);
            }
    }

    void SlotStrip::mouseUp (const juce::MouseEvent& e)
    {
        if (resizingEdge) { resizingEdge = false; return; }
        if (! dragStarted && ! e.mods.isPopupMenu() && headerArea().contains (e.getPosition()) && e.getNumberOfClicks() == 1)
        {
            if (embedded != nullptr) return;
            slot->showEditor (! slot->isEditorShowing());
        }
    }

    bool SlotStrip::isInterestedInDragSource (const SourceDetails& d)
    {
        return d.description.toString().startsWith ("slot:");
    }

    void SlotStrip::itemDropped (const SourceDetails& d)
    {
        dropHighlight = false;
        const int id = d.description.toString().fromFirstOccurrenceOf ("slot:", false, false).getIntValue();
        const int from = rack->indexOfSlot (id), to = rack->indexOfSlot (slot->getId());
        if (from >= 0 && to >= 0 && from != to)
        {
            rack->moveSlot (from, to);
            session.markDirty();
            session.sendChangeMessage();
        }
        repaint();
    }

    void SlotStrip::showMenu()
    {
        juce::PopupMenu m, channels, replace;
        juce::Array<juce::PluginDescription> list;
        replace = session.pluginManager.buildPluginMenu (1000, list);

        m.addSectionHeader (slot->getName());
        m.addItem (1, BAL_TR ("Ouvrir l'éditeur"), slot->isLoaded());
        m.addItem (2, BAL_TR ("Paramètres / MIDI-OSC learn…"), slot->isLoaded());
        m.addItem (3, BAL_TR ("Routing entrées / sorties…"), slot->isLoaded());
        if (InternalPlugins::isInternal (slot->getDescription()))
            m.addItem (4, BAL_TR ("Intégrer l'éditeur dans le rack (ou tirer le bord droit)"), canEmbedInRack(), embedded != nullptr);
        juce::PopupMenu lanes;
        lanes.addItem (50, BAL_TR ("En série (normal)"), true, slot->lane.load() == 0);
        for (int L = 1; L <= 4; ++L)
            lanes.addItem (50 + L, BAL_TR ("Branche parallèle ") + juce::String::charToString ((juce::juce_wchar) ('A' + L - 1)), true, slot->lane.load() == L);
        m.addSubMenu (BAL_TR ("Traitement parallèle"), lanes);
        m.addSeparator();
        m.addItem (10, BAL_TR ("Sandbox : isoler ce plugin dans un process séparé (protégé des crashs, +CPU, +latence)"), slot->isLoaded(), slot->isSandboxed());
        channels.addItem (20, BAL_TR ("Automatique"), true, slot->channelMode == PluginSlot::ChannelMode::automatic);
        channels.addItem (21, BAL_TR ("Stéréo forcé"), true, slot->channelMode == PluginSlot::ChannelMode::forceStereo);
        channels.addItem (22, BAL_TR ("Dual mono (2 instances liées)"), rack->getNumChannels() == 2, slot->channelMode == PluginSlot::ChannelMode::dualMono);
        m.addSubMenu (BAL_TR ("Canaux mono / stéréo"), channels, slot->isLoaded());
        m.addSeparator();
        m.addSubMenu (BAL_TR ("Remplacer par"), replace);
        juce::PopupMenu savePreset;
        savePreset.addItem (60, BAL_TR ("Ce plugin seul"));
        savePreset.addItem (61, BAL_TR ("Ce plugin et les suivants"));
        savePreset.addItem (62, BAL_TR ("Toute la chaîne"));
        m.addSubMenu (BAL_TR ("Enregistrer comme preset de chaîne"), savePreset);
        m.addItem (30, BAL_TR ("Renommer…"));
        m.addItem (31, BAL_TR ("Insérer un plugin avant…"));
        m.addSeparator();
        m.addItem (40, BAL_TR ("Supprimer"));

        juce::Component::SafePointer<SlotStrip> safe (this);
        branding::addToMenu (m);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&menuBtn), [safe, list] (int r)
        {
            if (safe == nullptr || r == 0) return;
            auto& self = *safe;
            auto& session = self.session;
            juce::String err;
            if (r == 1) self.slot->showEditor (true);
            else if (r == 2) self.showParameters();
            else if (r == 3) self.showRoutingEditor();
            else if (r == 4) self.setEmbedded (self.embedded == nullptr);
            else if (r >= 60 && r <= 62)
            {
                std::vector<int> ids;
                const auto all = self.rack->getSlots();
                const int me = self.rack->indexOfSlot (self.slot->getId());
                for (int k = 0; k < (int) all.size(); ++k)
                    if ((r == 60 && k == me) || (r == 61 && k >= me) || r == 62) ids.push_back (all[(size_t) k]->getId());
                auto rack = self.rack;
                auto* sess = &session;
                PresetDialogs::save (r == 60 ? self.slot->getName() : rack->name + " - chaine",
                                     [sess, rack, ids] (const juce::File& f) { return sess->saveChainPreset (*rack, ids, f); });
            }
            else if (r >= 50 && r <= 54) { self.slot->lane.store (r - 50); session.markDirty(); self.resized(); self.repaint(); session.sendChangeMessage(); }
            else if (r == 10)
            {
                self.setEmbedded (false);
                if (! session.reloadSlot (self.rack->getId(), self.slot->getId(), ! self.slot->isSandboxed(), self.slot->channelMode, err))
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "BAL", err);
            }
            else if (r >= 20 && r <= 22)
            {
                if (! session.reloadSlot (self.rack->getId(), self.slot->getId(), self.slot->isSandboxed(), (PluginSlot::ChannelMode) (r - 20), err))
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "BAL", err);
            }
            else if (r == 30)
            {
                auto* w = new juce::AlertWindow (BAL_TR ("Renommer"), BAL_TR ("Nom affiché du slot (vide = nom du plugin)"), juce::MessageBoxIconType::NoIcon);
                w->addTextEditor ("name", self.slot->userLabel);
                w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
                w->addButton (BAL_TR ("Annuler"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
                auto slot = self.slot;
                w->enterModalState (true, juce::ModalCallbackFunction::create ([w, slot, &session] (int res)
                {
                    if (res == 1) { slot->userLabel = w->getTextEditorContents ("name"); session.markDirty(); session.sendChangeMessage(); }
                }), true);
            }
            else if (r == 31) AddSlotButton::showInsertMenu (session, self.rack, self.rack->indexOfSlot (self.slot->getId()), &self);
            else if (r == 40) self.confirmRemove();
            else if (r >= 1000 && r - 1000 < list.size())
            {
                // remplacement : nouveau slot inséré à la même place, ancien supprimé
                const auto desc = list[r - 1000];
                const int idx = self.rack->indexOfSlot (self.slot->getId());
                auto rack = self.rack;
                const int oldId = self.slot->getId();
                auto oldSlot = self.slot;
                if (auto ns = session.insertPlugin (rack->getId(), idx, desc, session.pluginManager.shouldSandboxByDefault (desc), err))
                {
                    session.retargetAutomation (*oldSlot, *ns);   // les pistes d'automation suivent (paramètres par nom)
                    session.removePlugin (rack->getId(), oldId);
                }
                else juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "BAL", err);
            }
        });
    }

    void SlotStrip::showRoutingEditor()
    {
        juce::DialogWindow::LaunchOptions o;
        o.content.setOwned (new RoutingEditor (rack, slot));
        o.dialogTitle = BAL_TR ("Routing — ") + slot->getName();
        o.dialogBackgroundColour = col::bg;
        o.useNativeTitleBar = true;
        o.resizable = false;
        o.launchAsync();
    }

    void SlotStrip::showParameters()
    {
        juce::DialogWindow::LaunchOptions o;
        o.content.setOwned (new ParamsComponent (session, slot));
        o.dialogTitle = BAL_TR ("Paramètres — ") + slot->getName();
        o.dialogBackgroundColour = col::bg;
        o.useNativeTitleBar = true;
        o.resizable = true;
        o.launchAsync();
    }

    //==========================================================================
    void AddSlotButton::paint (juce::Graphics& g)
    {
        auto r = getLocalBounds().toFloat().reduced (5);
        g.setColour (isMouseOver() ? col::rackFace : col::bg);
        g.fillRoundedRectangle (r, 9.0f);
        juce::Path p; p.addRoundedRectangle (r, 9.0f);
        float dashes[] = { 6.0f, 5.0f };
        juce::PathStrokeType (1.4f).createDashedStroke (p, p, dashes, 2);
        g.setGradientFill (neonGradient (r, isMouseOver() ? 1.0f : 0.6f));
        g.fillPath (p);
        auto icon = r.withSizeKeepingCentre (40, 40).translated (0, -20);
        g.setGradientFill (neonGradient (icon, 0.25f));
        g.fillEllipse (icon.expanded (8));
        juce::Path plus;
        plus.addRoundedRectangle (icon.getCentreX() - 2.5f, icon.getY() + 4, 5.0f, icon.getHeight() - 8, 2.5f);
        plus.addRoundedRectangle (icon.getX() + 4, icon.getCentreY() - 2.5f, icon.getWidth() - 8, 5.0f, 2.5f);
        g.setGradientFill (neonGradient (icon));
        g.fillPath (plus);
        g.setColour (col::text);
        g.setFont (uiFont (14.0f, true));
        g.drawFittedText (BAL_TR ("Ajouter\nun plugin"), r.withTrimmedTop (r.getHeight() / 2 + 10).toNearestInt(), juce::Justification::centredTop, 2);
    }

    void AddSlotButton::mouseUp (const juce::MouseEvent&)
    {
        showInsertMenu (session, rack, -1, this);
    }

    void AddSlotButton::itemDropped (const SourceDetails& d)
    {
        const int id = d.description.toString().fromFirstOccurrenceOf ("slot:", false, false).getIntValue();
        const int from = rack->indexOfSlot (id);
        if (from >= 0) { rack->moveSlot (from, rack->getNumSlots() - 1); session.markDirty(); session.sendChangeMessage(); }
    }

    void AddSlotButton::showInsertMenu (Session& session, std::shared_ptr<Rack> rack, int index, juce::Component* anchor)
    {
        juce::Array<juce::PluginDescription> list;
        auto menu = session.pluginManager.buildPluginMenu (1, list);
        juce::Array<juce::File> presets;
        menu.addSeparator();
        menu.addItem (899998, BAL_TR ("Rechercher un plugin…"));
        menu.addSubMenu (BAL_TR ("Presets de chaîne / rack (avec réglages)"), PresetDialogs::menu (900000, presets));
        branding::addToMenu (menu);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor), [&session, rack, index, list, presets] (int r)
        {
            auto insertPreset = [&session, rack, index] (const juce::File& f)
            {
                juce::StringArray errs;
                session.insertChainPreset (rack->getId(), index, f, errs);
                PresetDialogs::reportErrors (errs);
            };
            auto insertDesc = [&session, rack, index] (const juce::PluginDescription& desc)
            {
                juce::String err;
                juce::MouseCursor::showWaitCursor();
                auto slot = session.insertPlugin (rack->getId(), index, desc, session.pluginManager.shouldSandboxByDefault (desc), err);
                juce::MouseCursor::hideWaitCursor();
                if (slot == nullptr)
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Chargement impossible"), desc.name + "\n" + err);
            };
            if (r == 899999) { PresetDialogs::browse (insertPreset); return; }
            if (r == 899998)   // recherche : même insertion, plugin choisi dans la liste filtrée
            {
                ui::openPluginSearch (list, [insertDesc, list] (int i) { if (juce::isPositiveAndBelow (i, list.size())) insertDesc (list[i]); });
                return;
            }
            if (r >= 900000 && r - 900000 < presets.size()) { insertPreset (presets[r - 900000]); return; }
            if (r <= 0 || r - 1 >= list.size()) return;
            insertDesc (list[r - 1]);
        });
    }
}
