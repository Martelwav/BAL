#include "../ThirdParty/qrcodegen/qrcodegen.hpp"
#include "SettingsWindows.h"
#include "Shortcuts.h"
#include "../Sandbox/SandboxRunner.h"
#include "../BalBranding.h"

namespace bal::ui
{
    namespace
    {
        std::unique_ptr<SettingsWindow>& instance()
        {
            static std::unique_ptr<SettingsWindow> w;
            return w;
        }

        //======================================================================
        class EnginesPage : public juce::Component, private juce::Timer
        {
        public:
            explicit EnginesPage (Session& s) : session (s)
            {
                addBtn.onClick = [this]
                {
                    const auto name = BAL_TR ("Moteur ") + juce::String::charToString ((juce::juce_wchar) ('A' + (int) session.getEngines().size()));
                    session.addEngine (name);
                    rebuild();
                };
                removeBtn.onClick = [this]
                {
                    auto engines = session.getEngines();
                    const int i = selector.getSelectedItemIndex();
                    if (engines.size() > 1 && juce::isPositiveAndBelow (i, (int) engines.size()))
                    {
                        deviceSelector.reset();   // il pointe sur la carte du moteur qu'on supprime
                        session.removeEngine (engines[(size_t) i]->getId());
                        rebuild();
                    }
                };
                selector.onChange = [this] { showEngine (selector.getSelectedItemIndex()); };
                nameEdit.onReturnKey = nameEdit.onFocusLost = [this]
                {
                    auto engines = session.getEngines();
                    const int i = selector.getSelectedItemIndex();
                    if (juce::isPositiveAndBelow (i, (int) engines.size()) && nameEdit.getText().isNotEmpty())
                    {
                        engines[(size_t) i]->name = nameEdit.getText();
                        session.markDirty();
                        session.sendChangeMessage();
                        selector.changeItemText (i + 1, nameEdit.getText());
                    }
                };
                info.setText (BAL_TR ("Chaque moteur ouvre son propre périphérique audio (ASIO, CoreAudio, WASAPI, DirectSound, JACK, ALSA) ") +
                              BAL_TR ("et fait tourner ses racks indépendamment. Attention : la plupart des pilotes ASIO n'acceptent ") +
                              BAL_TR ("qu'un seul périphérique ouvert à la fois."), juce::dontSendNotification);
                info.setColour (juce::Label::textColourId, col::dim);
                syncBtn.setTooltip (BAL_TR ("Ferme et rouvre la carte son de ce moteur, calée sur la fréquence du driver (comme redéclarer le moteur)"));
                syncBtn.onClick = [this]
                {
                    auto engines = session.getEngines();
                    const int i = selector.getSelectedItemIndex();
                    if (! juce::isPositiveAndBelow (i, (int) engines.size())) return;
                    const auto msg = engines[(size_t) i]->syncToDriver();
                    session.notify (engines[(size_t) i]->name + " : " + msg);
                    syncResult.setText (msg, juce::dontSendNotification);
                };
                multicore.setButtonText (BAL_TR ("Traitement multicœur des racks (") + juce::String (RackWorkerPool::defaultWorkers() + 1) + BAL_TR (" cœurs) : chaque rack sur son propre cœur, sandbox en parallèle"));
                multicore.setToggleState (AppSettings::multicore(), juce::dontSendNotification);
                multicore.setTooltip (BAL_TR ("Comme REAPER : avec plusieurs racks, la charge se répartit sur les cœurs du processeur. À couper seulement pour diagnostiquer un plugin récalcitrant."));
                multicore.onClick = [this]
                {
                    AppSettings::get().setValue ("audio.multicore", multicore.getToggleState());
                    AppSettings::get().saveIfNeeded();
                    RackWorkerPool::enabled.store (multicore.getToggleState());
                    for (auto* e : session.getEngines()) e->refreshRackPool();
                };
                lowLatBtn.setButtonText (BAL_TR ("Réduire la latence"));
                lowLatBtn.setTooltip (BAL_TR ("Windows Audio : passe en mode faible latence (buffer ~5 ms au lieu de 10 ms) si le pilote de la carte le permet"));
                lowLatBtn.onClick = [this]
                {
                    auto engines = session.getEngines();
                    const int i = selector.getSelectedItemIndex();
                    if (! juce::isPositiveAndBelow (i, (int) engines.size())) return;
                    const auto msg = engines[(size_t) i]->lowerWindowsAudioLatency();
                    session.notify (engines[(size_t) i]->name + " : " + msg);
                    syncResult.setText (msg, juce::dontSendNotification);
                };
                autoRate.setButtonText (BAL_TR ("Caler automatiquement la fréquence du moteur sur celle du driver (DirectSound, Windows Audio)"));
                autoRate.setToggleState (AppSettings::matchDriverRate(), juce::dontSendNotification);
                autoRate.setTooltip (BAL_TR ("À l'ouverture et quand des décrochages persistent, BAL reprend la fréquence réglée dans le panneau Son de Windows"));
                autoRate.onClick = [this]
                {
                    AppSettings::get().setValue ("matchDriverRate", autoRate.getToggleState());
                    AppSettings::get().saveIfNeeded();
                    AudioEngine::matchDriverRate.store (autoRate.getToggleState());
                };
                syncResult.setColour (juce::Label::textColourId, col::accent);
                clockWarn.setText (BAL_TR ("Décrochages : l'entrée et la sortie semblent être sur deux cartes différentes, dont les horloges dérivent en DirectSound / Windows Audio. Prenez la même carte en entrée et en sortie, décochez les entrées, ou passez en ASIO."), juce::dontSendNotification);
                clockWarn.setColour (juce::Label::textColourId, juce::Colour (0xffff6b5a));
                clockWarn.setMinimumHorizontalScale (1.0f);
                for (auto* c : std::initializer_list<juce::Component*> { &selector, &nameEdit, &addBtn, &removeBtn, &info, &syncBtn, &lowLatBtn, &autoRate, &multicore, &syncResult })
                    addAndMakeVisible (c);
                // plusieurs moteurs (cartes son mélangées) : mode avancé
                addBtn.setVisible (AppSettings::advanced());
                addBtn.setTooltip (BAL_TR ("Ajoute un moteur sur une autre carte son. Un rack peut prendre ses entrées sur un moteur et sortir sur un autre : BAL synchronise les horloges."));
                addChildComponent (clockWarn);
                rebuild();
                startTimer (500);
            }

            void timerCallback() override
            {
                auto engines = session.getEngines();
                const int i = selector.getSelectedItemIndex();
                const bool warn = juce::isPositiveAndBelow (i, (int) engines.size()) && engines[(size_t) i]->clockMismatchAudible();
                if (warn != clockWarn.isVisible()) { clockWarn.setVisible (warn); resized(); }
                bool wasapiShared = false;
                if (juce::isPositiveAndBelow (i, (int) engines.size()))
                    if (auto* d = engines[(size_t) i]->getDeviceManager().getCurrentAudioDevice())
                        wasapiShared = d->getTypeName() == "Windows Audio" || d->getTypeName() == "Windows Audio (Low Latency Mode)";
                lowLatBtn.setVisible (wasapiShared);
            }

            void rebuild()
            {
                selector.clear (juce::dontSendNotification);
                int i = 1;
                for (auto* e : session.getEngines()) selector.addItem (e->name, i++);
                selector.setSelectedItemIndex (0, juce::dontSendNotification);
                showEngine (0);
            }

            void showEngine (int index)
            {
                auto engines = session.getEngines();
                deviceSelector.reset();
                if (! juce::isPositiveAndBelow (index, (int) engines.size())) return;
                nameEdit.setText (engines[(size_t) index]->name, juce::dontSendNotification);
                deviceSelector = std::make_unique<juce::AudioDeviceSelectorComponent> (engines[(size_t) index]->getDeviceManager(),
                                                                                        0, 64, 0, 64, false, false, false, false);
                addAndMakeVisible (*deviceSelector);
                resized();
            }

            void resized() override
            {
                auto r = getLocalBounds().reduced (10);
                auto top = r.removeFromTop (28);
                selector.setBounds (top.removeFromLeft (200));
                top.removeFromLeft (8);
                nameEdit.setBounds (top.removeFromLeft (200));
                removeBtn.setBounds (top.removeFromRight (150));
                top.removeFromRight (6);
                addBtn.setBounds (top.removeFromRight (150));
                r.removeFromTop (6);
                info.setBounds (r.removeFromTop (40));
                auto sync = r.removeFromTop (34);
                syncBtn.setBounds (sync.removeFromLeft (220).reduced (0, 2));
                sync.removeFromLeft (6);
                lowLatBtn.setBounds (sync.removeFromLeft (170).reduced (0, 2));
                sync.removeFromLeft (10);
                syncResult.setBounds (sync);
                autoRate.setBounds (r.removeFromTop (28));
                multicore.setBounds (r.removeFromTop (28));
                if (clockWarn.isVisible()) clockWarn.setBounds (r.removeFromTop (40));
                r.removeFromTop (4);
                if (deviceSelector) deviceSelector->setBounds (r);
            }

        private:
            Session& session;
            juce::ComboBox selector;
            juce::TextEditor nameEdit;
            juce::TextButton addBtn { BAL_TR ("+ Ajouter un moteur") }, removeBtn { BAL_TR ("Supprimer ce moteur") };
            juce::Label info, syncResult, clockWarn;
            juce::TextButton syncBtn { BAL_TR ("Synchroniser sur le driver") }, lowLatBtn;
            juce::ToggleButton autoRate, multicore;
            std::unique_ptr<juce::AudioDeviceSelectorComponent> deviceSelector;
        };

        //======================================================================
        /** Scan des plugins dans un thread avec fenêtre de progression. Annuler coupe tout de suite
            l'analyse du plugin en cours (process de scan tué), au lieu d'attendre la fin du plugin. */
        class PluginScanTask : public juce::ThreadWithProgressWindow
        {
        public:
            PluginScanTask (PluginManager& pm, juce::AudioPluginFormat& fmt, std::function<void()> done)
                : juce::ThreadWithProgressWindow (BAL_TR ("Scan des plugins"), true, true, 2000, BAL_TR ("Annuler"), nullptr),
                  manager (pm), format (fmt), onDone (std::move (done)) {}

            void run() override
            {
                juce::PluginDirectoryScanner scanner (manager.getKnownPlugins(), format, format.getDefaultLocationsToSearch(), true,
                                                      PluginManager::getSettingsDirectory().getChildFile ("scan-crash.txt"), false);
                juce::String current;
                while (! threadShouldExit() && scanner.scanNextFile (true, current))
                    setStatusMessage (BAL_TR ("Analyse : ") + current);
            }

            void threadComplete (bool) override
            {
                manager.forgetCancelledFile();
                manager.saveKnownList();
                if (onDone) onDone();
            }

        private:
            PluginManager& manager;
            juce::AudioPluginFormat& format;
            std::function<void()> onDone;
        };

        class PluginsPage : public juce::Component
        {
        public:
            explicit PluginsPage (Session& s)
                : session (s),
                  list (s.pluginManager.getFormatManager(), s.pluginManager.getKnownPlugins(),
                        PluginManager::getSettingsDirectory().getChildFile ("scan-crash.txt"), nullptr, false)
            {
                sandboxDefault.setToggleState (session.pluginManager.sandboxThirdPartyByDefault, juce::dontSendNotification);
                sandboxDefault.onClick = [this]
                {
                    session.pluginManager.sandboxThirdPartyByDefault = sandboxDefault.getToggleState();
                    AppSettings::get().setValue ("sandboxDefault", sandboxDefault.getToggleState());
                    AppSettings::get().saveIfNeeded();
                };
                info.setText (BAL_TR ("Le scan s'exécute en arrière-plan, dans un process séparé : un plugin qui plante pendant l'analyse est ") +
                              BAL_TR ("simplement mis en liste noire. L'audio continue pendant le scan."), juce::dontSendNotification);
                // scan en arrière-plan : la fenêtre reste utilisable (barre de progression, bouton Annuler)
                list.setNumberOfThreadsForScanning (1);
                scanBtn.onClick = [this] { askAndScan(); };
                setButtonStyle (scanBtn, "primary");
                addAndMakeVisible (scanBtn);
                info.setColour (juce::Label::textColourId, col::dim);
                addAndMakeVisible (sandboxDefault);
                addAndMakeVisible (info);
                addAndMakeVisible (list);
            }
            ~PluginsPage() override { session.pluginManager.saveKnownList(); }

            void resized() override
            {
                auto r = getLocalBounds().reduced (10);
                auto top = r.removeFromTop (30);
                scanBtn.setBounds (top.removeFromRight (260).reduced (0, 1));
                sandboxDefault.setBounds (top);
                info.setBounds (r.removeFromTop (36));
                list.setBounds (r);
            }

        private:
            void askAndScan()
            {
                juce::Component::SafePointer<PluginsPage> safe (this);
                juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Scanner les plugins"),
                    BAL_TR ("Le scan peut durer plusieurs minutes selon le nombre de plugins installés.\n\n")
                    + BAL_TR ("Pendant le scan, une fenêtre de progression reste au premier plan et les fenêtres de BAL ")
                    + BAL_TR ("ne répondent plus aux clics (l'audio, lui, continue normalement). Ne fermez pas BAL.\n\n")
                    + BAL_TR ("Les plugins Waves (WaveShell) sont analysés un par un : comptez plusieurs minutes pour eux seuls.\n\n")
                    + BAL_TR ("À éviter en plein spectacle. Lancer le scan maintenant ?"),
                    BAL_TR ("Scanner"), BAL_TR ("Annuler"), nullptr,
                    juce::ModalCallbackFunction::create ([safe] (int r)
                    {
                        if (r == 0 || safe == nullptr) return;
                        // les shells Waves mis en liste noire par un ancien scan trop court (délai dépassé) sont réessayés
                        safe->session.pluginManager.unblacklistSlowShells();
                        auto& fm = safe->session.pluginManager.getFormatManager();
                        for (auto* f : fm.getFormats())
                            if (f->canScanForPlugins())   // VST3 (puis AU via « Options… » sur Mac)
                            {
                                safe->scanTask = std::make_unique<PluginScanTask> (safe->session.pluginManager, *f,
                                    [safe] { if (safe != nullptr) safe->list.repaint(); });
                                safe->scanTask->launchThread();
                                break;
                            }
                    }));
            }

            Session& session;
            juce::TextButton scanBtn { BAL_TR ("Scanner les plugins…") };
            juce::ToggleButton sandboxDefault { BAL_TR ("Charger les plugins tiers en sandbox par défaut (recommandé en live)") };
            juce::Label info;
            juce::PluginListComponent list;
            std::unique_ptr<PluginScanTask> scanTask;
        };

        //======================================================================
        class ControlPage : public juce::Component
        {
        public:
            explicit ControlPage (Session& s) : session (s)
            {
                auto& c = *session.control;
                const auto enabled = c.getEnabledMidiInputs();
                for (auto& d : juce::MidiInput::getAvailableDevices())
                {
                    auto* t = midiToggles.add (new juce::ToggleButton (d.name));
                    t->setToggleState (enabled.contains (d.identifier), juce::dontSendNotification);
                    t->getProperties().set ("id", d.identifier);
                    t->onClick = [this] { applyMidi(); };
                    addAndMakeVisible (t);
                }
                feedbackOut.addItem (BAL_TR ("(aucune)"), 1);
                int i = 2;
                for (auto& d : juce::MidiOutput::getAvailableDevices())
                {
                    feedbackOut.addItem (d.name, i);
                    outIds.add (d.identifier);
                    if (d.identifier == c.getMidiFeedbackOutput()) feedbackOut.setSelectedId (i, juce::dontSendNotification);
                    ++i;
                }
                if (feedbackOut.getSelectedId() == 0) feedbackOut.setSelectedId (1, juce::dontSendNotification);
                feedbackOut.onChange = [this]
                {
                    const int id = feedbackOut.getSelectedId();
                    session.control->setMidiFeedbackOutput (id >= 2 ? outIds[id - 2] : juce::String());
                    session.markDirty();
                };
                pcToggle.setToggleState (c.programChangeRecallsSnapshot, juce::dontSendNotification);
                pcToggle.onClick = [this] { session.control->programChangeRecallsSnapshot = pcToggle.getToggleState(); session.markDirty(); };

                oscPort.setText (juce::String (c.getOscReceivePort()), juce::dontSendNotification);
                oscPort.setInputRestrictions (5, "0123456789");
                oscPort.onReturnKey = oscPort.onFocusLost = [this]
                {
                    if (! session.control->setOscReceivePort (oscPort.getText().getIntValue()))
                        status.setText (BAL_TR ("Port OSC indisponible"), juce::dontSendNotification);
                    else status.setText (BAL_TR ("Écoute OSC sur le port ") + oscPort.getText(), juce::dontSendNotification);
                    session.markDirty();
                };
                fbHost.setText (c.oscFeedbackHost, juce::dontSendNotification);
                fbPort.setText (juce::String (c.oscFeedbackPort), juce::dontSendNotification);
                fbEnable.setToggleState (c.oscFeedbackEnabled, juce::dontSendNotification);
                auto applyFb = [this]
                {
                    session.control->setOscFeedback (fbHost.getText(), fbPort.getText().getIntValue(), fbEnable.getToggleState());
                    session.markDirty();
                };
                fbHost.onReturnKey = fbHost.onFocusLost = applyFb;
                fbPort.onReturnKey = fbPort.onFocusLost = applyFb;
                fbEnable.onClick = applyFb;

                help.setMultiLine (true);
                help.setReadOnly (true);
                help.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain));
                help.setText (
                    BAL_TR ("Schéma OSC intégré (index à partir de 1) :\n") +
                    (BAL_TR ("  /bal/snapshot/recall <n | \"nom\">     /bal/snapshot/next     /bal/snapshot/prev\n") + BAL_TR ("  /bal/rack/<r>/mute <0|1>   /bal/rack/<r>/ingain <dB>   /bal/rack/<r>/outgain <dB>\n") + BAL_TR ("  /bal/rack/<r>/slot/<s>/bypass|mute|solo <0|1>\n") + BAL_TR ("  /bal/rack/<r>/slot/<s>/ingain|outgain <dB>   /bal/rack/<r>/slot/<s>/mix <0..1>\n") + BAL_TR ("  /bal/rack/<r>/slot/<s>/param/<p> <0..1>\n") + BAL_TR ("  /bal/transport/play   /bal/transport/stop   /bal/transport/locate <\"hh:mm:ss:ff\" | secondes>\n\n")) +
                    BAL_TR ("Toute autre adresse peut être apprise : clic droit sur une commande > MIDI / OSC Learn.\n") +
                    BAL_TR ("MIDI : CC, notes (bascule pour les interrupteurs), pitch bend ; Program Change n = snapshot n.\n") +
                    BAL_TR ("Le retour (feedback) renvoie l'état des commandes mappées vers la sortie MIDI / l'hôte OSC."));

                for (auto* comp : std::initializer_list<juce::Component*> { &feedbackOut, &pcToggle, &oscPort, &fbHost, &fbPort, &fbEnable, &help, &status })
                    addAndMakeVisible (comp);
            }

            void applyMidi()
            {
                juce::StringArray ids;
                juce::StringArray listed;
                for (auto* t : midiToggles)
                {
                    const auto id = t->getProperties()["id"].toString();
                    listed.add (id);
                    if (t->getToggleState()) ids.add (id);
                }
                // contrôleurs activés mais débranchés en ce moment : ils restent activés
                for (auto& id : session.control->getEnabledMidiInputs()) if (! listed.contains (id)) ids.addIfNotAlreadyThere (id);
                session.control->setMidiInputsEnabled (ids);
                session.markDirty();
            }

            void paint (juce::Graphics& g) override
            {
                g.setColour (col::text);
                g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
                g.drawText (BAL_TR ("Entrées MIDI de contrôle"), 10, 6, 300, 20, juce::Justification::left);
                g.drawText (BAL_TR ("Retour MIDI (LED / faders motorisés)"), 360, 6, 300, 20, juce::Justification::left);
                g.drawText ("OSC", 360, 96, 300, 20, juce::Justification::left);
                g.setFont (12.0f);
                g.setColour (col::dim);
                g.drawText (BAL_TR ("Port de réception"), 360, 120, 120, 24, juce::Justification::left);
                g.drawText (BAL_TR ("Retour vers"), 360, 150, 120, 24, juce::Justification::left);
            }

            void resized() override
            {
                int y = 30;
                for (auto* t : midiToggles) { t->setBounds (10, y, 330, 22); y += 24; }
                feedbackOut.setBounds (360, 30, 300, 24);
                pcToggle.setBounds (360, 60, 400, 24);
                oscPort.setBounds (490, 120, 80, 24);
                fbHost.setBounds (490, 150, 140, 24);
                fbPort.setBounds (636, 150, 70, 24);
                fbEnable.setBounds (712, 150, 100, 24);
                status.setBounds (360, 178, 400, 20);
                help.setBounds (10, juce::jmax (y + 10, 210), getWidth() - 20, getHeight() - juce::jmax (y + 10, 210) - 10);
            }

        private:
            Session& session;
            juce::OwnedArray<juce::ToggleButton> midiToggles;
            juce::ComboBox feedbackOut;
            juce::StringArray outIds;
            juce::ToggleButton pcToggle { BAL_TR ("Program Change = rappel de snapshot") }, fbEnable { BAL_TR ("Actif") };
            juce::TextEditor oscPort, fbHost, fbPort, help;
            juce::Label status;
        };

        //======================================================================
        class TimecodePage : public juce::Component
        {
        public:
            explicit TimecodePage (Session& s) : session (s)
            {
                auto& tc = session.timecode;
                source.addItemList ({ BAL_TR ("Horloge interne"), BAL_TR ("LTC (entrée audio)"), "MTC (MIDI)" }, 1);
                source.setSelectedItemIndex ((int) tc.getSource(), juce::dontSendNotification);
                source.onChange = [this] { session.timecode.setSource ((TimecodeManager::Source) source.getSelectedItemIndex()); session.markDirty(); };

                int i = 1;
                for (auto* e : session.getEngines())
                {
                    engine.addItem (e->name, i);
                    engineIds.add (e->getId());
                    if (e->getId() == tc.ltcEngineId.load()) engine.setSelectedId (i, juce::dontSendNotification);
                    ++i;
                }
                engine.onChange = [this] { session.timecode.ltcEngineId.store (engineIds[engine.getSelectedId() - 1]); fillChannels(); session.markDirty(); };
                channel.onChange = [this] { session.timecode.ltcChannel.store (channel.getSelectedId() - 1); session.markDirty(); };
                fillChannels();

                mtc.addItem (BAL_TR ("(aucune)"), 1);
                i = 2;
                for (auto& d : juce::MidiInput::getAvailableDevices())
                {
                    mtc.addItem (d.name, i);
                    mtcIds.add (d.identifier);
                    if (d.identifier == tc.getMtcInput()) mtc.setSelectedId (i, juce::dontSendNotification);
                    ++i;
                }
                if (mtc.getSelectedId() == 0) mtc.setSelectedId (1, juce::dontSendNotification);
                mtc.onChange = [this] { session.timecode.setMtcInput (mtc.getSelectedId() >= 2 ? mtcIds[mtc.getSelectedId() - 2] : juce::String()); session.markDirty(); };

                freewheel.setRange (0, 100, 1);
                freewheel.setValue (tc.freewheelFrames.load(), juce::dontSendNotification);
                freewheel.setTextValueSuffix (BAL_TR (" images"));
                freewheel.setSliderStyle (juce::Slider::LinearHorizontal);
                freewheel.setTextBoxStyle (juce::Slider::TextBoxRight, false, 90, 20);
                freewheel.onValueChange = [this] { session.timecode.freewheelFrames.store ((int) freewheel.getValue()); session.markDirty(); };

                offset.setText (TimecodeFrame::fromSeconds (tc.offsetSeconds.load(), offsetFps()).toString(), juce::dontSendNotification);
                offset.onReturnKey = offset.onFocusLost = [this]
                {
                    double secs;
                    if (offset.getText() == TimecodeFrame::fromSeconds (session.timecode.offsetSeconds.load(), offsetFps()).toString()) return;   // rien changé
                    if (TimecodeFrame::parse (offset.getText(), offsetFps(), secs))
                    { session.timecode.offsetSeconds.store (secs); session.markDirty(); }
                };

                fps.addItemList ({ "24", "25", "29.97", "30" }, 1);
                const double f = tc.internalFps;
                fps.setSelectedItemIndex (f < 24.5 ? 0 : f < 25.5 ? 1 : f < 29.99 ? 2 : 3, juce::dontSendNotification);
                fps.onChange = [this] { static const double v[] = { 24, 25, 29.97, 30 }; session.timecode.internalFps = v[fps.getSelectedItemIndex()]; session.markDirty(); };

                for (auto* c : std::initializer_list<juce::Component*> { &source, &engine, &channel, &mtc, &freewheel, &offset, &fps })
                    addAndMakeVisible (c);
            }

            void fillChannels()
            {
                channel.clear (juce::dontSendNotification);
                auto* e = session.findEngine (session.timecode.ltcEngineId.load());
                const auto names = e ? session.getPlannedChannelNames (*e, false) : juce::StringArray();
                for (int c = 0; c < juce::jmax (1, names.size()); ++c)
                    channel.addItem ("In " + juce::String (c + 1) + "  " + names[c], c + 1);
                channel.setSelectedId (session.timecode.ltcChannel.load() + 1, juce::dontSendNotification);
            }

            void paint (juce::Graphics& g) override
            {
                g.setColour (col::dim);
                g.setFont (13.0f);
                const juce::String labels[] = { "Source", BAL_TR ("LTC : moteur"), BAL_TR ("LTC : entrée"), BAL_TR ("MTC : entrée MIDI"), BAL_TR ("Roue libre (perte de signal)"),
                                         BAL_TR ("Offset (début du spectacle)"), BAL_TR ("Cadence horloge interne") };
                for (int i = 0; i < 7; ++i) g.drawText (labels[i], 10, 14 + i * 36, 220, 24, juce::Justification::left);
                g.drawFittedText (BAL_TR ("Les automations et les cues utilisent le temps « timecode - offset ». En LTC, BAL détecte ") +
                                  BAL_TR ("automatiquement 24/25/29.97/30 i/s ; en cas de coupure du signal, la position continue pendant la durée ") +
                                  BAL_TR ("de roue libre puis se fige (aucun cue n'est redéclenché)."), 10, 280, getWidth() - 20, 60, juce::Justification::topLeft, 4);
            }

            void resized() override
            {
                int y = 14;
                for (auto* c : std::initializer_list<juce::Component*> { &source, &engine, &channel, &mtc, &freewheel, &offset, &fps })
                { c->setBounds (240, y, 300, 24); y += 36; }
            }

        private:
            Session& session;
            juce::ComboBox source, engine, channel, mtc, fps;
            juce::Array<int> engineIds;
            juce::StringArray mtcIds;
            juce::Slider freewheel;
            juce::TextEditor offset;
            /** Images par seconde de l'offset : la même à l'affichage et à la saisie. */
            double offsetFps() const
            {
                const auto& tc = session.timecode;
                return juce::jmax (24.0, tc.getSource() == TimecodeManager::Source::internal ? tc.internalFps : tc.getFps());
            }
        };

        //======================================================================
        class SandboxPage : public juce::Component
        {
        public:
            SandboxPage()
            {
                budget.setRange (0.1, 0.95, 0.05);
                budget.setValue (SandboxRunner::budgetFraction.load(), juce::dontSendNotification);
                budget.setSliderStyle (juce::Slider::LinearHorizontal);
                budget.setTextBoxStyle (juce::Slider::TextBoxRight, false, 80, 20);
                budget.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100)) + " %"; };
                budget.onValueChange = [this] { SandboxRunner::budgetFraction.store ((float) budget.getValue()); AppSettings::get().setValue ("sandboxBudget", budget.getValue()); };
                hang.setRange (100, 3000, 50);
                hang.setValue (SandboxRunner::hangTimeoutMs.load(), juce::dontSendNotification);
                hang.setSliderStyle (juce::Slider::LinearHorizontal);
                hang.setTextBoxStyle (juce::Slider::TextBoxRight, false, 80, 20);
                hang.setTextValueSuffix (" ms");
                hang.onValueChange = [this] { SandboxRunner::hangTimeoutMs.store (hang.getValue()); AppSettings::get().setValue ("sandboxHangMs", hang.getValue()); };
                addAndMakeVisible (budget);
                addAndMakeVisible (hang);
            }

            void paint (juce::Graphics& g) override
            {
                g.setColour (col::dim);
                g.setFont (13.0f);
                g.drawText (BAL_TR ("Temps accordé à un plugin sandboxé (part de la durée du bloc)"), 10, 14, 420, 24, juce::Justification::left);
                g.drawText (BAL_TR ("Délai avant de considérer un plugin bloqué et le relancer"), 10, 50, 420, 24, juce::Justification::left);
                g.drawFittedText (BAL_TR ("Chaque plugin en sandbox tourne dans son propre process. S'il plante, se bloque ou dépasse son temps, ") +
                                  BAL_TR ("son slot passe instantanément en signal sec (strap) sans couper l'audio, puis le process est relancé ") +
                                  BAL_TR ("et l'état du plugin restauré automatiquement. Après 5 crashs en une minute, le plugin reste désactivé."),
                                  10, 100, getWidth() - 20, 80, juce::Justification::topLeft, 5);
            }

            void resized() override
            {
                budget.setBounds (440, 14, 300, 24);
                hang.setBounds (440, 50, 300, 24);
            }

        private:
            juce::Slider budget, hang;
        };
        //======================================================================
        /** Affichage : taille d'interface, taille du texte, mode clair « daylight », fenêtres de plugins. */
        //======================================================================
        /** Télécommande web : téléphone / tablette sur le même réseau Wi-Fi. */
        class RemotePage : public juce::Component, private juce::Timer
        {
        public:
            explicit RemotePage (Session& s) : session (s)
            {
                auto& st = AppSettings::get();
                enable.setButtonText (BAL_TR ("Activer la télécommande (téléphone / tablette)"));
                enable.setToggleState (session.remote->isRunning(), juce::dontSendNotification);
                enable.onClick = [this] { apply(); };
                port.setText (st.getValue ("remotePort", "8080"), false);
                port.setInputRestrictions (5, "0123456789");
                pin.setText (st.getValue ("remotePin", ""), false);
                pin.setInputRestrictions (8, "0123456789");
                pin.setTextToShowWhenEmpty (BAL_TR ("aucun (réseau de confiance)"), col::dim);
                for (auto* e : { &port, &pin })
                {
                    e->onReturnKey = [this] { apply(); };
                    e->onFocusLost = [this] { if (port.getText() != lastPort || pin.getText() != lastPin) apply(); };
                    addAndMakeVisible (e);
                }
                lastPort = port.getText(); lastPin = pin.getText();
                openBtn.setButtonText (BAL_TR ("Ouvrir dans le navigateur de cet ordinateur"));
                openBtn.onClick = [this] { if (url.isNotEmpty()) juce::URL (url).launchInDefaultBrowser(); };
                addAndMakeVisible (enable);
                addAndMakeVisible (openBtn);
                refreshInfo();
                if (session.remote->isRunning()) runSelfTest();
                startTimer (1000);
            }

            void apply()
            {
                auto& st = AppSettings::get();
                st.setValue ("remotePort", port.getText().getIntValue() > 0 ? port.getText() : juce::String ("8080"));
                st.setValue ("remotePin", pin.getText());
                st.setValue ("remoteOn", enable.getToggleState());
                st.saveIfNeeded();
                error.clear();
                if (enable.getToggleState())
                {
                    const int p = juce::jlimit (1024, 65535, port.getText().getIntValue() > 0 ? port.getText().getIntValue() : 8080);
                    if (! session.remote->isRunning() || lastPort != port.getText() || lastPin != pin.getText())
                        error = session.remote->start (p, pin.getText());
                    if (error.isNotEmpty()) enable.setToggleState (false, juce::dontSendNotification);
                }
                else session.remote->stop();
                lastPin = pin.getText(); lastPort = port.getText();
                refreshInfo();
                if (session.remote->isRunning()) runSelfTest(); else testResult.clear();
            }

            void runSelfTest()
            {
                testResult = BAL_TR ("essai en cours…");
                testOk = false;
                juce::Component::SafePointer<RemotePage> safe (this);
                juce::Thread::launch ([safe, testedPort = session.remote->getPort()]   // sans toucher au serveur : BAL peut se fermer entre-temps
                {
                    const auto r = RemoteServer::testPort (testedPort, 4000);
                    juce::MessageManager::callAsync ([safe, r]
                    {
                        if (safe == nullptr) return;
                        safe->testOk = r.isEmpty();
                        safe->testResult = r.isEmpty() ? BAL_TR ("OK, la télécommande répond sur cet ordinateur") : BAL_TR ("ÉCHEC : ") + r;
                        safe->repaint();
                    });
                });
                repaint();
            }

            void refreshInfo()
            {
                const auto urls = session.remote->isRunning() ? session.remote->getUrls() : juce::StringArray();
                const auto u = urls.isEmpty() ? juce::String() : urls[0];
                allUrls = urls;
                if (u != url)
                {
                    url = u;
                    qr = makeQr (url);
                }
                openBtn.setEnabled (url.isNotEmpty());
                repaint();
            }

            static juce::Image makeQr (const juce::String& text)
            {
                if (text.isEmpty()) return {};
                const auto code = qrcodegen::QrCode::encodeText (text.toRawUTF8(), qrcodegen::QrCode::Ecc::MEDIUM);
                const int n = code.getSize(), border = 3, scale = 8;
                juce::Image img (juce::Image::RGB, (n + 2 * border) * scale, (n + 2 * border) * scale, true);
                juce::Graphics g (img);
                g.fillAll (juce::Colours::white);
                g.setColour (juce::Colours::black);
                for (int y = 0; y < n; ++y)
                    for (int x = 0; x < n; ++x)
                        if (code.getModule (x, y)) g.fillRect ((x + border) * scale, (y + border) * scale, scale, scale);
                return img;
            }

            void paint (juce::Graphics& g) override
            {
                g.setColour (col::text);
                g.setFont (uiFont (15.0f));
                g.drawText (BAL_TR ("Port"), 20, 64, 120, 26, juce::Justification::centredLeft);
                g.drawText (BAL_TR ("Code PIN"), 20, 104, 120, 26, juce::Justification::centredLeft);

                auto info = juce::Rectangle<int> (20, 150, 460, 230);
                g.setColour (col::dim);
                g.setFont (uiFont (14.0f));
                juce::String t;
                if (error.isNotEmpty()) { g.setColour (col::red); t = error; }
                else if (! session.remote->isRunning()) t = BAL_TR ("Télécommande arrêtée.");
                else if (allUrls.isEmpty()) t = BAL_TR ("Aucun réseau détecté : connectez cet ordinateur au Wi-Fi (ou au routeur) de la régie.");
                else
                {
                    t << BAL_TR ("Sur le téléphone ou la tablette, connecté au même réseau Wi-Fi, ouvrez :\n\n");
                    for (auto& a : allUrls) t << "      " << a << "\n";
                    t << BAL_TR ("\nou scannez le QR code avec l'appareil photo. Pages : Lecteur (GO, STOP, cue list), ")
                      << BAL_TR ("Pads, Snapshots, Racks (MUTE). Les notes des cues et snapshots s'affichent en gros.\n\n")
                      << BAL_TR ("Astuce : « Ajouter à l'écran d'accueil » en fait une vraie appli plein écran.\n")
                      << BAL_TR ("Appareils connectés : ") << session.remote->getNumRecentClients()
                      << BAL_TR ("  ·  connexions reçues : ") << session.remote->connectionsReceived.load()
                      << (session.remote->getLastClient().isNotEmpty() ? BAL_TR (" (dernière : ") + session.remote->getLastClient() + ")" : juce::String());
                    if (session.remote->getPort() != port.getText().getIntValue())
                        t << BAL_TR ("\nPort ") << port.getText() << BAL_TR (" occupé : BAL utilise le port ") << session.remote->getPort() << ".";
                }
                g.drawFittedText (t, info, juce::Justification::topLeft, 20);
                if (testResult.isNotEmpty() && error.isEmpty())
                {
                    g.setColour (testOk ? col::green : col::red);
                    g.setFont (titleFont (14.0f));
                    g.drawFittedText (BAL_TR ("Essai sur cet ordinateur : ") + testResult, 20, info.getBottom() + 4, 460, 36, juce::Justification::topLeft, 2);
                    g.setColour (col::dim);
                    g.setFont (uiFont (12.0f));
                    g.drawFittedText (BAL_TR ("Le téléphone n'y arrive pas ? Même Wi-Fi que l'ordinateur (pas un réseau invité), ")
                                      + BAL_TR ("autoriser BAL dans le pare-feu (Windows : « réseaux privés et publics »), essayer les autres adresses listées."),
                                      20, info.getBottom() + 40, 460, 48, juce::Justification::topLeft, 3);
                }
                if (url.isNotEmpty() && error.isEmpty())
                {
                    g.setFont (titleFont (22.0f));
                    g.setColour (col::accent);
                    g.drawText (url, 500, 104, getWidth() - 520, 30, juce::Justification::centred);
                }
                if (qr.isValid() && error.isEmpty())
                {
                    auto r = juce::Rectangle<int> (500, 144, getWidth() - 520, getHeight() - 220).reduced (10);
                    const int side = juce::jmin (r.getWidth(), r.getHeight());
                    g.drawImage (qr, r.withSizeKeepingCentre (side, side).toFloat(), juce::RectanglePlacement::centred, false);
                }
                g.setColour (col::dim);
                g.setFont (uiFont (12.0f));
                g.drawFittedText (BAL_TR ("Sécurité : la télécommande n'est accessible que sur le réseau local. Sur un réseau partagé (public, festival), ")
                                  + BAL_TR ("mettez un code PIN. Rouvrir le son d'un rack depuis la télécommande demande une confirmation."),
                                  20, getHeight() - 60, getWidth() - 40, 44, juce::Justification::topLeft, 3);
            }

            void resized() override
            {
                enable.setBounds (20, 18, 460, 28);
                port.setBounds (150, 64, 110, 26);
                pin.setBounds (150, 104, 110, 26);
                openBtn.setBounds (500, 18, getWidth() - 520, 30);
            }

        private:
            void timerCallback() override { if (session.remote->isRunning()) refreshInfo(); }
            Session& session;
            juce::ToggleButton enable;
            juce::TextEditor port, pin;
            juce::TextButton openBtn;
            juce::String url, error, lastPin, lastPort, testResult;
            bool testOk = false;
            juce::StringArray allUrls;
            juce::Image qr;
        };

        class DisplayPage : public juce::Component
        {
        public:
            DisplayPage()
            {
                auto setupSlider = [this] (juce::Slider& sl, double lo, double hi, double v, std::function<void (double)> apply)
                {
                    sl.setSliderStyle (juce::Slider::LinearHorizontal);
                    sl.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 22);
                    sl.setRange (lo, hi, 0.05);
                    sl.setValue (v, juce::dontSendNotification);
                    sl.textFromValueFunction = [] (double x) { return juce::String (juce::roundToInt (x * 100)) + " %"; };
                    sl.onDragEnd = [&sl, apply] { apply (sl.getValue()); };
                    sl.onValueChange = [&sl, apply] { if (! sl.isMouseButtonDown()) apply (sl.getValue()); };
                    addAndMakeVisible (sl);
                };
                setupSlider (uiScale, 0.7, 2.0, AppSettings::uiScale(), [] (double v)
                {
                    AppSettings::get().setValue ("uiScale", v);
                    AppSettings::get().saveIfNeeded();
                    juce::Desktop::getInstance().setGlobalScaleFactor ((float) v);
                });
                setupSlider (textSize, 0.8, 1.6, AppSettings::textScale(), [] (double v)
                {
                    AppSettings::get().setValue ("textScale", v);
                    AppSettings::get().saveIfNeeded();
                    textScale = (float) v;
                    juce::MessageManager::callAsync ([] { if (rebuildUi) rebuildUi(); });
                });

                themeSel.setSelected (AppSettings::daylight() ? 1 : 0);
                themeSel.onChange = [] (int i)
                {
                    AppSettings::get().setValue ("daylight", i == 1);
                    AppSettings::get().saveIfNeeded();
                    applyTheme (i == 1);
                    juce::MessageManager::callAsync ([] { if (rebuildUi) rebuildUi(); });
                };
                addAndMakeVisible (themeSel);

                langSel.setSelected (bal::isEnglish() ? 1 : 0);
                langSel.onChange = [] (int i)
                {
                    AppSettings::get().setValue ("language", i == 1 ? "en" : "fr");
                    AppSettings::get().saveIfNeeded();
                    bal::setLanguage (i == 1);
                    juce::MessageManager::callAsync ([] { if (rebuildUi) rebuildUi(); });
                };
                addAndMakeVisible (langSel);
                langSel.drawIcon = [] (juce::Graphics& g, int i, juce::Rectangle<float> r)
                {
                    if (i == 0) branding::drawBaguette (g, r); else branding::drawUkFlag (g, r);
                };

                modeSel.setSelected (AppSettings::advanced() ? 1 : 0);
                modeSel.onChange = [] (int i)
                {
                    AppSettings::setAdvanced (i == 1);
                    juce::MessageManager::callAsync ([] { if (rebuildUi) rebuildUi(); });
                };
                addAndMakeVisible (modeSel);

                onTop.setButtonText (BAL_TR ("Fenêtres des plugins toujours au-dessus de BAL"));
                onTop.setToggleState (AppSettings::pluginsOnTop(), juce::dontSendNotification);
                onTop.onClick = [this]
                {
                    AppSettings::get().setValue ("pluginsOnTop", onTop.getToggleState());
                    AppSettings::get().saveIfNeeded();
                    PluginWindow::keepOnTop.store (onTop.getToggleState());
                };
                addAndMakeVisible (onTop);
            }

            void paint (juce::Graphics& g) override
            {
                g.setColour (col::text);
                g.setFont (uiFont (15.0f, true));
                g.drawText (BAL_TR ("Taille de l'interface"), 20, 24, 260, 24, juce::Justification::centredLeft);
                g.drawText (BAL_TR ("Taille du texte"), 20, 70, 260, 24, juce::Justification::centredLeft);
                g.drawText (BAL_TR ("Affichage"), 20, 116, 260, 24, juce::Justification::centredLeft);
                g.drawText (BAL_TR ("Fenêtres des plugins"), 20, 166, 260, 24, juce::Justification::centredLeft);
                g.drawText (BAL_TR ("Langue"), 20, 214, 260, 24, juce::Justification::centredLeft);
                g.drawText (BAL_TR ("Mode de l'interface"), 20, 260, 260, 24, juce::Justification::centredLeft);
                g.setColour (col::dim);
                g.setFont (uiFont (13.0f));
                g.drawFittedText (BAL_TR ("La taille de l'interface agrandit tout (pratique sur un écran 4K ou de loin en régie). ")
                                  + BAL_TR ("La taille du texte n'agrandit que les écritures. ")
                                  + BAL_TR ("Le mode « daylight » passe en affichage clair, lisible en plein jour ou sous les projecteurs ; ")
                                  + BAL_TR ("raccourci par défaut : Ctrl/Cmd + Maj + L. L'audio n'est jamais interrompu par ces changements."),
                                  20, 316, getWidth() - 40, 80, juce::Justification::topLeft, 5);
                g.drawFittedText (BAL_TR ("Mode simple : racks, lecteur audio et multipiste. Le mode avancé ajoute la timeline et les cues, ")
                                  + BAL_TR ("les snapshots, le timecode, les mappings / performances / journal et le mélange de cartes son ")
                                  + BAL_TR ("(entrées d'une carte, sorties d'une autre, synchronisées). Rien n'est supprimé en repassant en simple."),
                                  20, 396, getWidth() - 40, 60, juce::Justification::topLeft, 4);
            }

            void resized() override
            {
                uiScale.setBounds (290, 24, 360, 26);
                textSize.setBounds (290, 70, 360, 26);
                themeSel.setBounds (290, 112, 300, 34);
                onTop.setBounds (290, 164, 420, 28);
                langSel.setBounds (290, 208, 300, 34);
                modeSel.setBounds (290, 254, 300, 34);
            }

        private:
            juce::Slider uiScale, textSize;
            Segmented themeSel { { BAL_TR ("Sombre"), BAL_TR ("Daylight (clair)") } };
            Segmented langSel { { juce::String (juce::CharPointer_UTF8 ("Français")), juce::String ("English") } };
            Segmented modeSel { { BAL_TR ("Simple"), BAL_TR ("Avancé") } };
            juce::ToggleButton onTop;
        };

        //======================================================================
        /** Raccourcis clavier : toutes les actions, modifiables ; plus les touches des pads / cues. */
        class ShortcutsPage : public juce::Component, private juce::ListBoxModel
        {
        public:
            explicit ShortcutsPage (Session& s) : session (s)
            {
                list.setModel (this);
                list.setRowHeight (30);
                addAndMakeVisible (list);
                resetBtn.onClick = [this]
                {
                    Shortcuts::get().resetAll();
                    list.repaint();
                };
                addAndMakeVisible (resetBtn);
                search.setTextToShowWhenEmpty (BAL_TR ("Rechercher une action ou une touche (ex. : snapshot, GO, Ctrl+S, F8…)"), col::faint);
                search.setFont (uiFont (15.0f));
                search.onTextChange = [this] { rebuildRows(); };
                search.onEscapeKey = [this] { search.clear(); rebuildRows(); };
                addAndMakeVisible (search);
                rebuildRows();
            }

            /** Minuscules sans accents : « réglages » trouve « Réglages » comme « reglages ». */
            static juce::String fold (const juce::String& s)
            {
                auto t = s.toLowerCase();
                const char* from[] = { "é", "è", "ê", "ë", "à", "â", "ä", "î", "ï", "ô", "ö", "ù", "û", "ü", "ç", "œ" };
                const char* to[]   = { "e", "e", "e", "e", "a", "a", "a", "i", "i", "o", "o", "u", "u", "u", "c", "oe" };
                for (size_t i = 0; i < std::size (from); ++i) t = t.replace (juce::String::fromUTF8 (from[i]), to[i]);
                return t;
            }

            void rebuildRows()
            {
                rows.clear();
                const auto q = fold (search.getText().trim());
                auto matches = [&] (const juce::String& name, const juce::String& cat, const juce::KeyPress& k)
                {
                    if (q.isEmpty()) return true;
                    const auto hay = fold (name + " " + cat + " " + Shortcuts::describe (k) + " " + k.getTextDescription());
                    for (auto& w : juce::StringArray::fromTokens (q, " ", ""))
                        if (w.isNotEmpty() && ! hay.contains (w)) return false;
                    return true;
                };
                auto addHeader = [&] (const juce::String& h, size_t& headerPos) { headerPos = rows.size(); rows.push_back ({ true, h, {}, nullptr }); };
                auto dropEmptyHeader = [&] (size_t headerPos) { if (headerPos + 1 == rows.size()) rows.pop_back(); };

                juce::String cat;
                size_t hp = 0;
                for (auto& a : Shortcuts::get().getActions())
                {
                    if (a.category != cat) { if (cat.isNotEmpty()) dropEmptyHeader (hp); addHeader (a.category, hp); cat = a.category; }
                    if (matches (a.name, a.category, Shortcuts::get().getKey (a.id))) rows.push_back ({ false, a.name, a.id, nullptr });
                }
                dropEmptyHeader (hp);
                addHeader (BAL_TR ("Pads et cues (touches assignées dans l'inspecteur du lecteur)"), hp);
                auto& pl = *session.player;
                auto keyOfCue = [] (const std::shared_ptr<AudioCue>& c) { return c->hotkey.isEmpty() ? juce::KeyPress() : juce::KeyPress::createFromDescription (c->hotkey); };
                for (int i = 0; i < AudioPlayer::numPads; ++i)
                    if (auto p = pl.pads[(size_t) i])
                    {
                        const auto nm = "Pad " + juce::String (i + 1) + BAL_TR (" — ") + p->name;
                        if (matches (nm, "pad", keyOfCue (p))) rows.push_back ({ false, nm, {}, p });
                    }
                for (auto& c : pl.cues)
                    if (matches ("Cue " + c->name, "cue", keyOfCue (c))) rows.push_back ({ false, "Cue " + c->name, {}, c });
                dropEmptyHeader (hp);
                // touches assignées avec le bouton LEARN (n'importe quel bouton de l'interface)
                addHeader (BAL_TR ("Touches assignées avec LEARN"), hp);
                auto& km = session.control->keyMappings;
                for (size_t i = 0; i < km.size(); ++i)
                {
                    const auto nm = session.describeTarget (km[i].target);
                    if (matches (nm, "learn", juce::KeyPress::createFromDescription (km[i].key)))
                    {
                        Row r { false, nm, {}, nullptr };
                        r.keyMap = (int) i;
                        rows.push_back (r);
                    }
                }
                dropEmptyHeader (hp);
                list.updateContent();
                list.repaint();
            }

            void resized() override
            {
                auto r = getLocalBounds().reduced (12);
                search.setBounds (r.removeFromTop (34));
                r.removeFromTop (8);
                auto bottom = r.removeFromBottom (36);
                resetBtn.setBounds (bottom.removeFromRight (240).reduced (0, 3));
                r.removeFromBottom (6);
                list.setBounds (r);
            }

            void paint (juce::Graphics& g) override
            {
                g.setColour (col::dim);
                g.setFont (uiFont (12.5f));
                g.drawText (BAL_TR ("Double-clic (ou « Modifier ») pour changer une touche  ·  clic droit : effacer"),
                            getLocalBounds().removeFromBottom (44).reduced (14, 0), juce::Justification::centredLeft);
            }

        private:
            struct Row { bool header; juce::String name, id; std::shared_ptr<AudioCue> cue; int keyMap = -1; };

            juce::KeyPress keyOf (const Row& r) const
            {
                if (r.keyMap >= 0)
                    return juce::isPositiveAndBelow (r.keyMap, (int) session.control->keyMappings.size())
                               ? juce::KeyPress::createFromDescription (session.control->keyMappings[(size_t) r.keyMap].key) : juce::KeyPress();
                if (r.cue != nullptr) return r.cue->hotkey.isEmpty() ? juce::KeyPress() : juce::KeyPress::createFromDescription (r.cue->hotkey);
                return Shortcuts::get().getKey (r.id);
            }

            int getNumRows() override { return (int) rows.size(); }
            void paintListBoxItem (int i, juce::Graphics& g, int w, int h, bool selected) override
            {
                if (! juce::isPositiveAndBelow (i, (int) rows.size())) return;
                auto& r = rows[(size_t) i];
                if (r.header)
                {
                    g.setColour (col::panel);
                    g.fillRect (0, 0, w, h);
                    g.setColour (col::accent);
                    g.setFont (uiFont (13.0f, true));
                    g.drawText (r.name.toUpperCase(), 10, 0, w - 20, h, juce::Justification::centredLeft);
                    return;
                }
                g.setColour (selected ? col::panel2 : (i % 2 ? col::row : col::bg));
                g.fillRect (0, 0, w, h);
                g.setColour (col::text);
                g.setFont (uiFont (14.0f));
                g.drawText (r.name, 22, 0, w - 330, h, juce::Justification::centredLeft);
                const auto k = keyOf (r);
                auto keyArea = juce::Rectangle<float> ((float) w - 300.0f, 4.0f, 190.0f, (float) h - 8.0f);
                g.setColour (k.isValid() ? col::panel2 : col::row);
                g.fillRoundedRectangle (keyArea, 5.0f);
                g.setColour (col::line);
                g.drawRoundedRectangle (keyArea, 5.0f, 1.0f);
                g.setColour (k.isValid() ? col::text : col::faint);
                g.setFont (uiFont (14.0f, true));
                g.drawText (Shortcuts::describe (k), keyArea, juce::Justification::centred);
                g.setColour (col::dim);
                g.setFont (uiFont (12.5f));
                g.drawText (BAL_TR ("Modifier"), w - 100, 0, 90, h, juce::Justification::centred);
            }

            void edit (int i)
            {
                if (! juce::isPositiveAndBelow (i, (int) rows.size()) || rows[(size_t) i].header) return;
                auto row = rows[(size_t) i];
                juce::Component::SafePointer<ShortcutsPage> safe (this);
                KeyCaptureComponent::launch ([safe, row] (juce::KeyPress k)
                {
                    if (row.keyMap >= 0)
                    {
                        if (safe == nullptr) return;
                        auto& km = safe->session.control->keyMappings;
                        if (! juce::isPositiveAndBelow (row.keyMap, (int) km.size())) return;
                        if (k.isValid()) km[(size_t) row.keyMap].key = k.getTextDescription();
                        else km.erase (km.begin() + row.keyMap);
                        safe->session.markDirty();
                        safe->rebuildRows();
                        return;
                    }
                    if (row.cue != nullptr) row.cue->hotkey = k.isValid() ? k.getTextDescription() : juce::String();
                    else Shortcuts::get().setKey (row.id, k);
                    if (safe != nullptr) { safe->session.markDirty(); safe->list.repaint(); }
                });
            }

            void listBoxItemClicked (int i, const juce::MouseEvent& e) override
            {
                if (! juce::isPositiveAndBelow (i, (int) rows.size()) || rows[(size_t) i].header) return;
                auto& r = rows[(size_t) i];
                if (e.mods.isPopupMenu())
                {
                    if (r.keyMap >= 0)
                    {
                        auto& km = session.control->keyMappings;
                        if (juce::isPositiveAndBelow (r.keyMap, (int) km.size())) km.erase (km.begin() + r.keyMap);
                        session.markDirty();
                        rebuildRows();
                        return;
                    }
                    if (r.cue != nullptr) r.cue->hotkey = {};
                    else Shortcuts::get().setKey (r.id, juce::KeyPress());
                    session.markDirty();
                    list.repaint();
                }
                else if (e.x > list.getWidth() - 110) edit (i);
            }
            void listBoxItemDoubleClicked (int i, const juce::MouseEvent&) override { edit (i); }

            Session& session;
            juce::ListBox list;
            juce::TextButton resetBtn { BAL_TR ("Réinitialiser les raccourcis") };
            juce::TextEditor search;
            std::vector<Row> rows;
        };

    }

    //==========================================================================
    SettingsWindow::SettingsWindow (Session& s, int tab)
        : DocumentWindow (BAL_TR ("Réglages BAL"), col::bg, DocumentWindow::closeButton)
    {
        struct Holder : public juce::Component
        {
            std::unique_ptr<juce::TabbedComponent> tabs;
            void resized() override { tabs->setBounds (getLocalBounds().withTrimmedBottom (22)); }
            void paint (juce::Graphics& g) override
            {
                g.fillAll (col::panel);
                branding::drawFavSignature (g, getLocalBounds().removeFromBottom (24).toFloat().reduced (10, 0), col::text.withAlpha (0.3f), 11.0f);
            }
        };
        auto* holder = new Holder();
        holder->tabs = std::make_unique<juce::TabbedComponent> (juce::TabbedButtonBar::TabsAtTop);
        auto* tabs = holder->tabs.get();
        holder->addAndMakeVisible (tabs);
        tabs->addTab ("Audio", col::bg, new EnginesPage (s), true);
        tabs->addTab ("Plugins", col::bg, new PluginsPage (s), true);
        tabs->addTab ("MIDI / OSC", col::bg, new ControlPage (s), true);
        tabs->addTab ("Timecode", col::bg, new TimecodePage (s), true);
        tabs->addTab ("Sandbox", col::bg, new SandboxPage(), true);
        tabs->addTab (BAL_TR ("Affichage"), col::bg, new DisplayPage(), true);
        tabs->addTab (BAL_TR ("Raccourcis"), col::bg, new ShortcutsPage (s), true);
        tabs->addTab (BAL_TR ("Télécommande"), col::bg, new RemotePage (s), true);
        tabs->setCurrentTabIndex (tab);
        holder->setSize (900, 662);
        setContentOwned (holder, true);
        setUsingNativeTitleBar (true);
        setResizable (true, false);
        centreWithSize (900, 662);
        setVisible (true);
    }

    void SettingsWindow::closeButtonPressed()
    {
        juce::MessageManager::callAsync ([] { instance().reset(); });
    }

    void SettingsWindow::closeIfOpen() { instance().reset(); }

    void SettingsWindow::refreshIfOpen (Session& s)
    {
        auto& w = instance();
        if (w == nullptr) return;
        int tab = 0;
        if (auto* tc = dynamic_cast<juce::TabbedComponent*> (w->getContentComponent()->getChildComponent (0))) tab = tc->getCurrentTabIndex();
        const auto bounds = w->getBounds();
        w.reset();
        show (s, tab);
        instance()->setBounds (bounds);
    }

    void SettingsWindow::show (Session& s, int tab)
    {
        instance() = std::make_unique<SettingsWindow> (s, tab);
        instance()->toFront (true);
    }
}
