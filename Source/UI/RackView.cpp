#include "../BalBranding.h"
#include "RackView.h"
#include "WireView.h"

namespace bal::ui
{
    RackHeader::RackHeader (Session& s, std::shared_ptr<Rack> r)
        : session (s), rack (std::move (r)), inGain (s), outGain (s), muteBtn (s)
    {
        nameEdit.setText (rack->name, juce::dontSendNotification);
        nameEdit.setEditable (false, true);
        nameEdit.setFont (titleFont (24.0f));
        nameEdit.onTextChange = [this] { rack->name = nameEdit.getText(); session.markDirty(); session.sendChangeMessage(); };
        addAndMakeVisible (nameEdit);

        for (int c = 1; c <= maxRackChannels; ++c)
            channels.addItem (c == 1 ? "Mono" : c == 2 ? BAL_TR ("Stéréo") : juce::String (c) + BAL_TR (" canaux"), c);
        channels.setSelectedId (rack->getNumChannels(), juce::dontSendNotification);
        channels.onChange = [this]
        {
            juce::MouseCursor::showWaitCursor();
            rack->setNumChannels (channels.getSelectedId(), session.pluginManager);
            juce::MouseCursor::hideWaitCursor();
            rebuildIo();
            session.markDirty();
            session.sendChangeMessage();
        };
        addAndMakeVisible (channels);

        int i = 1;
        for (auto* e : session.getEngines())
        {
            engineBox.addItem (e->name, i);
            if (e->getId() == rack->engineId) engineBox.setSelectedId (i, juce::dontSendNotification);
            ++i;
        }
        engineBox.onChange = [this]
        {
            auto engines = session.getEngines();
            const int idx = engineBox.getSelectedId() - 1;
            if (! juce::isPositiveAndBelow (idx, (int) engines.size()) || engines[(size_t) idx]->getId() == rack->engineId) return;
            if (auto* old = session.findEngine (rack->engineId)) old->removeRack (rack->getId());
            engines[(size_t) idx]->addRack (rack);
            rebuildIo();
            session.markDirty();
            session.sendChangeMessage();
        };
        addAndMakeVisible (engineBox);

        // entrées : ce moteur ou un autre (synchronisation automatique des horloges)
        inEngineBox.addItem (BAL_TR ("Même moteur"), 1);
        i = 2;
        for (auto* e : session.getEngines())
        {
            if (e->getId() != rack->engineId) inEngineBox.addItem (e->name + BAL_TR (" (synchro auto)"), 1000 + e->getId());
            ++i;
        }
        inEngineBox.setSelectedId (rack->inputEngineId.load() == 0 || rack->inputEngineId.load() == rack->engineId ? 1 : 1000 + rack->inputEngineId.load(),
                                   juce::dontSendNotification);
        inEngineBox.onChange = [this]
        {
            const int sel = inEngineBox.getSelectedId();
            session.setRackInputEngine (rack->getId(), sel >= 1000 ? sel - 1000 : 0);
            rebuildIo();
        };
        inEngineBox.setTooltip ((BAL_TR ("Moteur qui fournit les entrées physiques du rack. S'il s'agit d'un autre périphérique, BAL synchronise ") + BAL_TR ("les deux horloges (rééchantillonnage adaptatif) : plus de clics ni de décrochages.")));
        addAndMakeVisible (inEngineBox);

        for (auto* k : { &inGain, &outGain })
        {
            k->setRange (-60.0, 12.0, 0.1);
            k->setSkewFactorFromMidPoint (-12.0);
            k->setTextValueSuffix (" dB");
            k->setDoubleClickReturnValue (true, 0.0);
            k->setSliderStyle (juce::Slider::LinearHorizontal);
            k->setTextBoxStyle (juce::Slider::TextBoxRight, false, 62, 18);
            addAndMakeVisible (*k);
        }
        inGain.target.type = ControlTarget::Type::rackInGain;   inGain.target.rackId = rack->getId();
        outGain.target.type = ControlTarget::Type::rackOutGain; outGain.target.rackId = rack->getId();
        inGain.onValueChange = [this] { session.setTargetValue (inGain.target, ControlTarget::gainDbToNorm ((float) inGain.getValue()), Session::ChangeSource::ui); };
        outGain.onValueChange = [this] { session.setTargetValue (outGain.target, ControlTarget::gainDbToNorm ((float) outGain.getValue()), Session::ChangeSource::ui); };

        muteBtn.target.type = ControlTarget::Type::rackMute; muteBtn.target.rackId = rack->getId();
        muteBtn.onClick = [this] { session.setTargetValue (muteBtn.target, muteBtn.getToggleState() ? 1.0f : 0.0f, Session::ChangeSource::ui); };
        addAndMakeVisible (muteBtn);

        info.setFont (uiFont (12.0f));
        info.setColour (juce::Label::textColourId, col::dim);
        info.setJustificationType (juce::Justification::topLeft);
        info.setMinimumHorizontalScale (0.8f);
        addAndMakeVisible (info);

        setButtonStyle (addPluginBtn, "neon");
        inGain.getProperties().set ("neon", true);
        outGain.getProperties().set ("neon", true);
        for (auto& m : inMeters) m.neon = true;
        for (auto& m : outMeters) m.neon = true;
        addPluginBtn.setTooltip (BAL_TR ("Ajouter un plugin en fin de chaîne : banque BAL ou vos VST3 / AU scannés (Menu > Plugins)"));
        addPluginBtn.onClick = [this] { AddSlotButton::showInsertMenu (session, rack, -1, &addPluginBtn); };
        addAndMakeVisible (addPluginBtn);
        editorsBtn.onClick = [this] { if (onOpenAllEditors) onOpenAllEditors(); };
        wireBtn.setClickingTogglesState (true);
        wireBtn.onClick = [this] { if (onWireView) onWireView (wireBtn.getToggleState()); };
        pdcBtn.setClickingTogglesState (true);
        pdcBtn.setToggleState (rack->delayCompensation.load(), juce::dontSendNotification);
        pdcBtn.onClick = [this] { rack->delayCompensation.store (pdcBtn.getToggleState()); session.markDirty(); };
        for (auto* b : { &editorsBtn, &wireBtn, &pdcBtn }) addAndMakeVisible (b);
        styleCaption (cIn, BAL_TR ("ENTRÉES"));
        styleCaption (cOut, BAL_TR ("SORTIES"));
        styleCaption (cInGain, BAL_TR ("VOL. ENTRÉE"));
        styleCaption (cOutGain, BAL_TR ("VOL. SORTIE"));
        styleCaption (cMeterIn, BAL_TR ("ENT."), juce::Justification::centred);
        styleCaption (cMeterOut, BAL_TR ("SORT."), juce::Justification::centred);
        styleCaption (cFormat, BAL_TR ("CANAUX  ·  MOTEUR  ·  ENTRÉES DE"));
        for (auto* l : { &cIn, &cOut, &cInGain, &cOutGain, &cMeterIn, &cMeterOut, &cFormat }) addAndMakeVisible (l);
        muteBtn.setTooltip (BAL_TR ("Coupe la sortie du rack (fondu 20 ms). Un nouveau rack démarre muté (anti-larsen)  ·  clic droit : MIDI / OSC learn"));
        inGain.setTooltip (BAL_TR ("Volume d'entrée du rack  ·  double-clic : 0 dB  ·  clic droit : learn"));
        outGain.setTooltip (BAL_TR ("Volume de sortie du rack  ·  double-clic : 0 dB  ·  clic droit : learn"));
        nameEdit.setTooltip (BAL_TR ("Double-clic pour renommer le rack"));

        for (int c = 0; c < 2; ++c)
        {
            inMeters[c].source = [this, c] { return rack->inMeters[c].readAndDecay (0.0f); };
            outMeters[c].source = [this, c] { return rack->outMeters[c].readAndDecay (0.0f); };
            addAndMakeVisible (inMeters[c]);
            addAndMakeVisible (outMeters[c]);
        }
        rebuildIo();
        refresh();
    }

    void RackHeader::rebuildIo()
    {
        inputs.clear(); outputs.clear();
        auto* engine = session.findEngine (rack->engineId);
        auto* inEngine = session.findEngineExact (rack->getInputEngineId());
        if (inEngine == nullptr) inEngine = engine;
        const auto inNames = inEngine ? session.getPlannedChannelNames (*inEngine, false) : juce::StringArray();
        const auto outNames = engine ? session.getPlannedChannelNames (*engine, true) : juce::StringArray();
        for (int c = 0; c < rack->getNumChannels(); ++c)
        {
            auto* in = inputs.add (new juce::ComboBox());
            auto* out = outputs.add (new juce::TextButton());
            in->addItem (BAL_TR ("—"), 1000);
            for (int i = 0; i < inNames.size(); ++i)  in->addItem ("In " + juce::String (i + 1) + "  " + inNames[i], i + 1);
            const int curIn = rack->inputMap[(size_t) c].load();
            in->setSelectedId (curIn >= 0 ? curIn + 1 : 1000, juce::dontSendNotification);
            in->onChange = [this, c, in] { rack->inputMap[(size_t) c].store (in->getSelectedId() == 1000 ? -1 : in->getSelectedId() - 1); session.markDirty(); };
            out->setButtonText (describeOutputs (c));
            out->onClick = [this, c] { showOutputMenu (c); };
            in->setTooltip (BAL_TR ("Entrée physique du canal ") + juce::String (c + 1));
            out->setTooltip (BAL_TR ("Sorties physiques du canal ") + juce::String (c + 1) + BAL_TR (" : cochez-en autant que nécessaire"));
            addAndMakeVisible (in);
            addAndMakeVisible (out);
        }
        resized();
    }

    juce::String RackHeader::describeOutputs (int c) const
    {
        const auto mask = rack->getOutputMask (c);
        juce::StringArray parts;
        for (int o = 0; o < 64; ++o) if ((mask >> o) & 1u) parts.add ("Out " + juce::String (o + 1));
        return parts.isEmpty() ? BAL_TR ("—") : parts.joinIntoString (" + ");
    }

    void RackHeader::showOutputMenu (int c)
    {
        auto* engine = session.findEngine (rack->engineId);
        const auto names = engine ? session.getPlannedChannelNames (*engine, true) : juce::StringArray();
        const auto mask = rack->getOutputMask (c);
        juce::PopupMenu m;
        m.addSectionHeader (BAL_TR ("Sorties du canal ") + juce::String (c + 1) + BAL_TR (" (plusieurs possibles)"));
        for (int o = 0; o < juce::jmin (64, juce::jmax (2, names.size())); ++o)
            m.addItem (o + 1, "Out " + juce::String (o + 1) + (o < names.size() ? "  " + names[o] : juce::String()), true, ((mask >> o) & 1u) != 0);
        m.addSeparator();
        m.addItem (1000, BAL_TR ("Aucune sortie"));
        juce::Component::SafePointer<RackHeader> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (outputs[c]), [safe, c, mask] (int r)
        {
            if (safe == nullptr || r == 0) return;
            auto& self = *safe;
            if (r == 1000) self.rack->setOutputMask (c, 0);
            else self.rack->setOutputMask (c, mask ^ ((juce::uint64) 1 << (r - 1)));
            self.session.markDirty();
            self.outputs[c]->setButtonText (self.describeOutputs (c));
            if (r != 1000) self.showOutputMenu (c);   // le menu reste ouvert pour cocher d'autres sorties
        });
    }

    void RackHeader::refresh()
    {
        for (int c = 0; c < outputs.size(); ++c)
            if (const auto t = describeOutputs (c); outputs[c]->getButtonText() != t) outputs[c]->setButtonText (t);
        if (! inGain.isMouseButtonDown())  inGain.setValue (rack->inGainDb.load(), juce::dontSendNotification);
        if (! outGain.isMouseButtonDown()) outGain.setValue (rack->outGainDb.load(), juce::dontSendNotification);
        if (muteBtn.getToggleState() != rack->mute.load()) { muteBtn.setToggleState (rack->mute.load(), juce::dontSendNotification); repaint(); }
        pdcBtn.setToggleState (rack->delayCompensation.load(), juce::dontSendNotification);
        const int lat = rack->getTotalLatencySamples();
        const double sr = rack->getSampleRate();
        auto* engine = session.findEngine (rack->engineId);
        const int dev = engine ? engine->getDeviceLatencySamples() : 0;
        const double msf = 1000.0 / juce::jmax (1.0, sr);
        juce::String extra;
        if (rack->bridgeLatency.load() > 0) extra << BAL_TR (" (dont synchro ") << juce::String (rack->bridgeLatency.load() * msf, 1) << " ms)";
        if (rack->delayCompensation.load()) extra << BAL_TR (" · Compensation ON");
        info.setText (juce::String (rack->getNumSlots()) + BAL_TR (" plugin(s) · chaîne ") + juce::String (lat * msf, 2) + " ms" + extra + BAL_TR (" · entrée › sortie ")
                      + juce::String ((lat + dev) * msf, 1) + BAL_TR (" ms · CPU ") + juce::String (rack->cpuLoad.load() * 100.0f, 1) + " %",
                      juce::dontSendNotification);
        info.setColour (juce::Label::textColourId, rack->cpuLoad.load() > 0.7f ? col::red : col::dim);
        for (auto& m : inMeters) m.update();
        for (auto& m : outMeters) m.update();
    }

    void RackHeader::paint (juce::Graphics& g)
    {
        auto r = getLocalBounds().toFloat().reduced (4.0f);
        drawRackUnit (g, r, ! rack->mute.load(), true);
        if (rack->mute.load())
        {
            g.setColour (col::red.withAlpha (0.85f));
            g.drawRoundedRectangle (r.reduced (1.0f), 9.0f, 2.0f);
        }
        // pulsation du logo en filigrane, derrière le nom
        drawNeonPulse (g, juce::Rectangle<float> (r.getX() + 140.0f, r.getY() + 8.0f, 130.0f, 34.0f), 0.3f);
    }

    void RackHeader::resized()
    {
        auto r = getLocalBounds().reduced (18, 12);

        // colonne droite : gros MUTE + vumètres
        auto meters = r.removeFromRight (56);
        cMeterIn.setBounds (meters.getX() - 4, meters.getBottom() - 12, 30, 12);
        cMeterOut.setBounds (meters.getX() + 26, meters.getBottom() - 12, 34, 12);
        meters.removeFromBottom (14);
        for (int c = 0; c < 2; ++c)
        {
            inMeters[c].setBounds (meters.getX() + 2 + c * 10, meters.getY(), 8, meters.getHeight());
            outMeters[c].setBounds (meters.getX() + 32 + c * 10, meters.getY(), 8, meters.getHeight());
        }
        r.removeFromRight (8);
        muteBtn.setBounds (r.removeFromRight (124).withSizeKeepingCentre (124, juce::jmin (r.getHeight(), 92)));
        r.removeFromRight (12);

        // ligne 1 : nom, format, moteurs, infos
        auto row1 = r.removeFromTop (40);
        nameEdit.setBounds (row1.removeFromLeft (230));
        row1.removeFromLeft (8);
        auto fmt = row1.removeFromLeft (juce::jmin (380, row1.getWidth()));
        cFormat.setBounds (fmt.removeFromTop (13));
        channels.setBounds (fmt.removeFromLeft (84).reduced (0, 1));
        fmt.removeFromLeft (4);
        engineBox.setBounds (fmt.removeFromLeft (120).reduced (0, 1));
        fmt.removeFromLeft (4);
        inEngineBox.setBounds (fmt.reduced (0, 1));
        row1.removeFromLeft (12);
        info.setBounds (row1);

        r.removeFromTop (10);
        // ligne 2 : outils | E/S physiques | volumes
        auto row2 = r;
        addPluginBtn.setBounds (row2.removeFromLeft (178).withSizeKeepingCentre (178, 46));
        row2.removeFromLeft (6);
        for (auto* b : { &editorsBtn, &wireBtn, &pdcBtn })
        {
            b->setBounds (row2.removeFromLeft (40).withSizeKeepingCentre (38, 38));
            row2.removeFromLeft (2);
        }
        row2.removeFromLeft (12);

        auto gains = row2.removeFromRight (juce::jmin (220, row2.getWidth() / 2));
        auto g1 = gains.removeFromTop (gains.getHeight() / 2);
        cInGain.setBounds (g1.removeFromLeft (74));
        inGain.setBounds (g1);
        cOutGain.setBounds (gains.removeFromLeft (74));
        outGain.setBounds (gains);
        row2.removeFromRight (10);

        auto io = row2;
        auto inRow = io.removeFromTop (io.getHeight() / 2), outRow = io;
        cIn.setBounds (inRow.removeFromLeft (64));
        cOut.setBounds (outRow.removeFromLeft (64));
        const int n = juce::jmax (1, inputs.size());
        const int w = juce::jmin (150, inRow.getWidth() / n);
        for (int c = 0; c < inputs.size(); ++c)
        {
            inputs[c]->setBounds (inRow.getX() + c * w, inRow.getY() + 2, w - 3, inRow.getHeight() - 4);
            outputs[c]->setBounds (outRow.getX() + c * w, outRow.getY() + 2, w - 3, outRow.getHeight() - 4);
        }
    }

    //==========================================================================
    RackView::RackView (Session& s) : session (s)
    {
        viewport.setViewedComponent (&stripHolder, false);
        viewport.setScrollBarsShown (false, true);
        addAndMakeVisible (viewport);
    }

    void RackView::setRack (std::shared_ptr<Rack> r)
    {
        if (r == rack && header != nullptr) { rebuildStrips(); return; }
        rack = std::move (r);
        header.reset();
        if (rack != nullptr)
        {
            header = std::make_unique<RackHeader> (session, rack);
            header->onWireView = [this] (bool b) { setWireView (b); };
            header->onOpenAllEditors = [this] { openAllEditors(); };
            header->setWireViewShown (showWires);
            addAndMakeVisible (*header);
            addButton = std::make_unique<AddSlotButton> (session, rack);
        }
        else addButton.reset();
        shownIds.clear();
        rebuildStrips();
        setWireView (showWires);
        resized();
    }

    void RackView::setWireView (bool b)
    {
        showWires = b && rack != nullptr;
        wireViewport.setViewedComponent (nullptr, false);
        wireView.reset();
        if (showWires)
        {
            wireView = std::make_unique<WireView> (session, rack);
            wireViewport.setViewedComponent (wireView.get(), false);
            wireViewport.setScrollBarsShown (false, true);
            addAndMakeVisible (wireViewport);
        }
        wireViewport.setVisible (showWires);
        viewport.setVisible (! showWires);
        if (header) header->setWireViewShown (showWires);
        resized();
    }

    void RackView::openAllEditors()
    {
        if (rack == nullptr) return;
        int i = 0;
        for (auto& s : rack->getSlots())
        {
            bool embeddedHere = false;
            for (auto* st : strips) if (st->getSlotId() == s->getId() && st->isEmbedded()) embeddedHere = true;
            if (embeddedHere || ! s->isLoaded()) continue;
            s->showEditor (true);
            ++i;
        }
        // cascade : chaque fenêtre décalée pour qu'on les voie toutes
        juce::Timer::callAfterDelay (120, [i]
        {
            int k = 0;
            auto* main = juce::TopLevelWindow::getTopLevelWindow (0);
            juce::Point<int> origin = main != nullptr ? main->getScreenPosition() + juce::Point<int> (80, 120) : juce::Point<int> (80, 120);
            for (int w = juce::TopLevelWindow::getNumTopLevelWindows(); --w >= 0;)
                if (auto* pw = dynamic_cast<PluginWindow*> (juce::TopLevelWindow::getTopLevelWindow (w)))
                {
                    pw->setTopLeftPosition (origin + juce::Point<int> (k * 46, k * 36));
                    pw->bringToFront();
                    ++k;
                }
            juce::ignoreUnused (i);
        });
    }

    void RackView::rebuildStrips()
    {
        std::vector<int> ids;
        if (rack != nullptr) for (auto& s : rack->getSlots()) ids.push_back (s->getId());
        if (ids == shownIds && strips.size() == (int) ids.size()) return;
        shownIds = ids;
        strips.clear();
        if (rack == nullptr) return;
        for (auto& s : rack->getSlots())
        {
            auto* st = strips.add (new SlotStrip (session, rack, s));
            st->onWidthChanged = [this] { resized(); };
            stripHolder.addAndMakeVisible (st);
            if (strips.size() == 2 && juce::SystemStats::getEnvironmentVariable ("BAL_DEMO_EMBED", {}).isNotEmpty())
                juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<SlotStrip> (st)] { if (sp) sp->setEmbedded (true); });
        }
        if (addButton) stripHolder.addAndMakeVisible (*addButton);
        if (header) header->rebuildIo();
        resized();
    }

    void RackView::refresh()
    {
        if (rack == nullptr) return;
        rebuildStrips();
        if (header) header->refresh();
        for (auto* s : strips) s->refresh();
    }

    void RackView::paint (juce::Graphics& g)
    {
        g.setFont (uiFont (16.0f));
        g.setColour (col::dim);
        if (rack == nullptr)
            g.drawText (BAL_TR ("Aucun rack. Ajoutez-en un avec « Ajouter un rack »."), getLocalBounds(), juce::Justification::centred);
        else if (strips.isEmpty())
            g.drawFittedText ((BAL_TR ("Chaîne vide : cliquez sur « Ajouter un plugin » (en haut) ou sur la case + ci-dessous.\n") + BAL_TR ("Vos plugins VST3 / AU : Menu > Plugins : scanner, puis ils apparaissent dans la liste.")),
                              getLocalBounds().withTrimmedTop (headerH + 10).withTrimmedLeft (130).reduced (20), juce::Justification::centredLeft, 3);
    }

    void RackView::resized()
    {
        auto r = getLocalBounds();
        if (header) header->setBounds (r.removeFromTop (headerH));
        r.removeFromTop (6);
        viewport.setBounds (r);
        if (wireView)
        {
            wireViewport.setBounds (r);
            const int h = r.getHeight() - wireViewport.getScrollBarThickness();
            wireView->setSize (r.getWidth(), h);   // calcule la largeur idéale
            wireView->setSize (juce::jmax (r.getWidth(), static_cast<WireView*> (wireView.get())->getIdealWidth()), h);
        }
        const int h = juce::jmax (300, r.getHeight() - viewport.getScrollBarThickness());
        int x = 0;
        for (auto* s : strips) { s->setBounds (x, 0, s->getPreferredWidth(), h); x += s->getPreferredWidth() + 4; }
        if (addButton) { addButton->setBounds (x, 0, 110, h); x += 114; }
        stripHolder.setSize (juce::jmax (x, r.getWidth()), h);
    }
}

#include "PresetDialogs.h"
#include "LiveLock.h"
namespace bal::ui
{
    bool RackView::isInterestedInFileDrag (const juce::StringArray& f)
    {
        if (rack == nullptr || liveLocked.load()) return false;
        for (auto& x : f) if (Session::isPresetFile (juce::File (x))) return true;
        return false;
    }

    void RackView::filesDropped (const juce::StringArray& f, int, int)
    {
        juce::StringArray errs;
        for (auto& x : f)
            if (Session::isPresetFile (juce::File (x))) session.insertChainPreset (rack->getId(), -1, juce::File (x), errs);
        PresetDialogs::reportErrors (errs);
    }
}
