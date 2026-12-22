#include "../Core/SystemLoad.h"
#include "../BalBranding.h"
#include "TimelinePanel.h"
#include "LiveLock.h"
#include "SnapshotPanel.h"

namespace bal::ui
{
    //==========================================================================
    class TimelinePanel::Timeline : public juce::Component,
                                    private juce::ScrollBar::Listener
    {
    public:
        Timeline (Session& s, SnapshotPanel& sp) : session (s), snaps (sp)
        {
            styleToggle (recBtn, col::red);
            recBtn.setToggleState (session.automation->recordArmed.load(), juce::dontSendNotification);
            recBtn.onClick = [this] { session.automation->recordArmed.store (recBtn.getToggleState()); };
            recBtn.setTooltip (BAL_TR ("Enregistre les mouvements (UI / MIDI / OSC) quand le timecode défile"));
            styleToggle (playBtn, col::green);
            playBtn.setToggleState (session.automation->playbackEnabled.load(), juce::dontSendNotification);
            playBtn.onClick = [this] { session.automation->playbackEnabled.store (playBtn.getToggleState()); };
            styleToggle (followBtn, col::accent);
            followBtn.setToggleState (true, juce::dontSendNotification);
            addCueBtn.onClick = [this] { addCue(); };
            addCueBtn.setTooltip (BAL_TR ("Ajoute un cue à la position actuelle qui rappelle le snapshot sélectionné"));
            zoomIn.onClick = [this] { viewLength = juce::jmax (2.0, viewLength * 0.5); repaint(); };
            zoomOut.onClick = [this] { viewLength = juce::jmin (6 * 3600.0, viewLength * 2.0); repaint(); };
            for (auto* b : { &recBtn, &playBtn, &followBtn, &addCueBtn, &zoomIn, &zoomOut }) addAndMakeVisible (b);
            setLearnable (recBtn);
            setLearnable (playBtn);

            // sélection temporelle + grille + copier / coller
            selectTool.setClickingTogglesState (true);
            selectTool.setTooltip (BAL_TR ("Outil sélection : glisser pour choisir une portion (aussi : Maj + glisser). Ctrl/Cmd+C / X / V, Suppr"));
            grid.addItemList ({ BAL_TR ("Grille : off"), BAL_TR ("Grille : 1 image"), BAL_TR ("Grille : 0,1 s"), BAL_TR ("Grille : 0,5 s"), BAL_TR ("Grille : 1 s"), BAL_TR ("Grille : 5 s"), BAL_TR ("Grille : 10 s") }, 1);
            grid.setSelectedId (5, juce::dontSendNotification);
            grid.onChange = [this] { repaint(); };
            copyBtn.onClick = [this] { copySelection (false); };
            cutBtn.onClick = [this] { copySelection (true); };
            pasteBtn.onClick = [this] { paste(); };
            delBtn.onClick = [this] { deleteSelection(); };
            copyBtn.setTooltip (BAL_TR ("Copier la portion (Ctrl/Cmd + C)"));
            pasteBtn.setTooltip (BAL_TR ("Coller à la tête de lecture ou au dernier clic (Ctrl/Cmd + V)"));
            for (auto* b : std::initializer_list<juce::Component*> { &selectTool, &grid, &copyBtn, &cutBtn, &pasteBtn, &delBtn }) addAndMakeVisible (b);

            // pistes d'automation sur n'importe quel paramètre de n'importe quel plugin
            addLaneBtn.onClick = [this] { if (! blockedByLiveLock (&addLaneBtn)) showAddLaneMenu(); };
            addLastBtn.onClick = [this]
            {
                if (blockedByLiveLock (&addLastBtn)) return;
                const auto t = session.getLastTouchedTarget();
                if (! t.isValid())
                {
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Automation",
                        BAL_TR ("Bougez d'abord un réglage dans l'éditeur d'un plugin, puis cliquez ici."));
                    return;
                }
                addLane (t);
            };
            addLaneBtn.setTooltip (BAL_TR ("Ajouter une piste d'automation : Rack › Plugin › Paramètre (tous les plugins, BAL et VST3 / AU)"));
            addLastBtn.setTooltip (BAL_TR ("Créer la piste du dernier réglage touché dans l'éditeur d'un plugin"));
            addAndMakeVisible (addLaneBtn);
            addAndMakeVisible (addLastBtn);
            setWantsKeyboardFocus (true);
            addChildComponent (laneBar);
            laneBar.addListener (this);
        }

        void scrollBarMoved (juce::ScrollBar*, double start) override { laneScroll = juce::roundToInt (start); repaint(); }

        /** Barre de défilement des pistes : visible quand elles ne tiennent pas dans la hauteur. */
        void updateLaneBar()
        {
            const int top = lanesTop(), visible = juce::jmax (1, getHeight() - top), total = (int) session.automation->lanes.size() * laneH;
            const bool need = total > visible && getHeight() > top + 20;
            laneScroll = need ? juce::jlimit (0, total - visible, laneScroll) : 0;
            laneBar.setBounds (getWidth() - 12, top, 12, visible);
            laneBar.setRangeLimits (0.0, juce::jmax (total, visible), juce::dontSendNotification);
            laneBar.setCurrentRange (laneScroll, visible, juce::dontSendNotification);
            laneBar.setVisible (need);
        }

        bool keyPressed (const juce::KeyPress& k) override
        {
            const auto cmd = juce::ModifierKeys::commandModifier;
            if (k == juce::KeyPress ('c', cmd, 0)) { copySelection (false); return true; }
            if (k == juce::KeyPress ('x', cmd, 0)) { copySelection (true); return true; }
            if (k == juce::KeyPress ('v', cmd, 0)) { paste(); return true; }
            if (k == juce::KeyPress ('d', cmd, 0)) { if (hasSelection()) { pasteAt = selEnd; paste(); } return true; }
            if (k.isKeyCode (juce::KeyPress::deleteKey) || k.isKeyCode (juce::KeyPress::backspaceKey)) { deleteSelection(); return true; }
            if (k.isKeyCode (juce::KeyPress::escapeKey) && hasSelection()) { selStart = selEnd = 0.0; repaint(); return true; }
            return false;
        }

        void refresh()
        {
            const double pos = session.timecode.getPositionSeconds();
            if (followBtn.getToggleState() && session.timecode.isRunning() && ! isMouseButtonDown())
                if (pos < viewStart || pos > viewStart + viewLength * 0.9)
                    viewStart = juce::jmax (0.0, pos - viewLength * 0.1);
            recBtn.setToggleState (session.automation->recordArmed.load(), juce::dontSendNotification);
            updateLaneBar();
            repaint();
        }

        void resized() override
        {
            // Barre d'outils en grands boutons (34 px), répartie sur plusieurs lignes si la fenêtre
            // est trop étroite plutôt que de rétrécir les libellés.
            const int btnH = 34, gap = 6, w = getWidth() - 8;
            struct Item { juce::Component* c; int width; int spaceBefore; };
            const Item items[] = {
                { &recBtn, 150, 0 }, { &playBtn, 176, gap }, { &followBtn, 100, gap }, { &addCueBtn, 176, 14 },
                { &selectTool, 120, 14 }, { &grid, 150, gap },
                { &copyBtn, 86, gap }, { &cutBtn, 86, gap }, { &pasteBtn, 86, gap }, { &delBtn, 86, gap },
                { &addLaneBtn, 150, 14 }, { &addLastBtn, 168, gap },
                { &zoomIn, 90, 14 }, { &zoomOut, 90, gap } };
            int x = 4, y = 4;
            for (auto& it : items)
            {
                const int sp = x > 4 ? it.spaceBefore : 0;
                if (x > 4 && x + sp + it.width > w) { x = 4; y += btnH + 4; }
                else x += sp;
                it.c->setBounds (x, y, it.width, btnH);
                x += it.width;
            }
            const int newH = y + btnH + 4;
            if (newH != toolbarH) { toolbarH = newH; repaint(); }
            updateLaneBar();
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (col::bg);
            auto area = getLocalBounds().withTrimmedTop (toolbarH);
            auto ruler = area.removeFromTop (rulerH);
            auto cueRow = area.removeFromTop (cueH);
            const auto content = area;
            const float x0 = (float) headerW;

            // règle
            g.setColour (col::panel);
            g.fillRect (ruler);
            g.setColour (col::dim);
            g.setFont (12.5f);
            const double step = niceStep (viewLength / 8.0);
            for (double t = std::floor (viewStart / step) * step; t < viewStart + viewLength; t += step)
            {
                const float x = timeToX (t);
                if (x < x0) continue;
                g.drawVerticalLine ((int) x, (float) ruler.getY(), (float) getHeight());
                g.drawText (TimecodeFrame::fromSeconds (t + session.timecode.offsetSeconds.load(), session.timecode.getFps()).toString(),
                            (int) x + 3, ruler.getY(), 90, ruler.getHeight(), juce::Justification::left);
            }

            // cues
            g.setColour (col::panel.darker (0.2f));
            g.fillRect (cueRow);
            g.setColour (col::text);
            g.drawText ("CUES", cueRow.withWidth (headerW).reduced (8, 0), juce::Justification::centredLeft);
            {
                const juce::ScopedLock sl (session.automation->lock);
                for (auto& c : session.automation->cues)
                {
                    const float x = timeToX (c.time);
                    if (x < x0 || x > (float) getWidth()) continue;
                    const int snapIndex = session.indexOfSnapshotId (c.snapshotId);
                    const auto label = (c.name.isNotEmpty() ? c.name : juce::String ("Cue"))
                                     + (snapIndex >= 0 ? " > " + session.snapshots[(size_t) snapIndex].name : juce::String (" > ?"));
                    g.setColour (c.enabled ? col::orange : col::dim);
                    juce::Path flag;
                    flag.addTriangle (x, (float) cueRow.getY() + 2, x + 10, (float) cueRow.getY() + 8, x, (float) cueRow.getY() + 14);
                    g.fillPath (flag);
                    g.drawVerticalLine ((int) x, (float) cueRow.getY(), (float) getHeight());
                    g.drawText (label, (int) x + 12, cueRow.getY(), 220, cueRow.getHeight(), juce::Justification::left);
                }

                // pistes d'automation
                const juce::Graphics::ScopedSaveState laneClip (g);
                g.reduceClipRegion (content);
                int y = content.getY() - laneScroll;
                for (auto& l : session.automation->lanes)
                {
                    juce::Rectangle<int> row (0, y, getWidth(), laneH);
                    g.setColour (col::panel);
                    g.fillRect (row.withWidth (headerW));
                    g.setColour (l.enabled ? col::text : col::dim);
                    g.setFont (11.0f);
                    g.drawFittedText (session.describeTarget (l.target), row.withWidth (headerW).reduced (8, 4), juce::Justification::centredLeft, 2);
                    g.setColour (col::line);
                    g.drawHorizontalLine (row.getBottom() - 1, 0.0f, (float) getWidth());

                    auto curve = row.withTrimmedLeft (headerW).reduced (0, 6).toFloat();
                    juce::Path p;
                    bool started = false;
                    for (float x = curve.getX(); x <= curve.getRight(); x += 2.0f)
                    {
                        const float v = l.points.empty() ? 0.0f : l.valueAt (xToTime (x));
                        const float yy = curve.getBottom() - v * curve.getHeight();
                        if (! started) { p.startNewSubPath (x, yy); started = true; } else p.lineTo (x, yy);
                    }
                    if (! l.points.empty())
                    {
                        g.setColour ((l.enabled ? col::accent : col::dim).withAlpha (0.9f));
                        g.strokePath (p, juce::PathStrokeType (1.6f));
                    }
                    for (auto& pt : l.points)
                    {
                        const float x = timeToX (pt.time);
                        if (x < curve.getX() - 4 || x > curve.getRight() + 4) continue;
                        g.setColour (col::text);
                        g.fillEllipse (x - 3.5f, curve.getBottom() - pt.value * curve.getHeight() - 3.5f, 7.0f, 7.0f);
                    }
                    y += laneH;
                }
                if (session.automation->lanes.empty())
                {
                    g.setColour (col::dim);
                    g.drawFittedText (BAL_TR ("Aucune automation. Clic droit sur un potard / bouton > « Ajouter un point d'automation », ") +
                                      BAL_TR ("ou armez REC et bougez les commandes pendant que le timecode défile."),
                                      content.withTrimmedLeft (headerW).reduced (10), juce::Justification::topLeft, 3);
                }
            }

            // valeur lisible sous la souris
            if (hoverLane >= 0)
            {
                const juce::ScopedLock sl (session.automation->lock);
                if (hoverLane < (int) session.automation->lanes.size())
                {
                    auto& l = session.automation->lanes[(size_t) hoverLane];
                    const double t = xToTime (hoverPos.x);
                    const auto txt = TimecodeFrame::fromSeconds (t + session.timecode.offsetSeconds.load(), session.timecode.getFps()).toString()
                                     + "   " + session.describeValue (l.target, l.points.empty() ? 0.0f : l.valueAt (t));
                    g.setFont (uiFont (12.0f, true));
                    const float w = textWidth (g.getCurrentFont(), txt) + 14.0f;
                    juce::Rectangle<float> box (juce::jmin (hoverPos.x + 12.0f, (float) getWidth() - w - 4.0f), hoverPos.y - 26.0f, w, 20.0f);
                    g.setColour (col::panel2.withAlpha (0.95f));
                    g.fillRoundedRectangle (box, 4.0f);
                    g.setColour (col::text);
                    g.drawText (txt, box, juce::Justification::centred);
                }
            }

            // grille
            if (const double gs = gridStep(); gs > 0.0 && viewLength / gs < 600.0)
            {
                g.setColour (col::line.withAlpha (0.35f));
                for (double t = std::floor (viewStart / gs) * gs; t < viewStart + viewLength; t += gs)
                    if (const float x = timeToX (t); x >= x0) g.drawVerticalLine ((int) x, (float) content.getY(), (float) getHeight());
            }
            // sélection temporelle
            if (hasSelection())
            {
                const float a = juce::jmax (x0, timeToX (selStart)), b = timeToX (selEnd);
                const int yTop = selFromCues ? cueRow.getY() : juce::jmax (content.getY(), content.getY() + juce::jmax (0, selLaneA) * laneH - laneScroll);
                const int yBot = selLaneB >= 0 ? juce::jmax (content.getY(), content.getY() + (selLaneB + 1) * laneH - laneScroll) : (selFromCues ? cueRow.getBottom() : getHeight());
                juce::Rectangle<float> sel (a, (float) yTop, juce::jmax (1.0f, b - a), (float) (yBot - yTop));
                g.setColour (col::accent.withAlpha (0.16f));
                g.fillRect (sel);
                g.setColour (col::accent);
                g.drawRect (sel, 1.0f);
                g.setFont (uiFont (11.0f, true));
                g.drawText (juce::String (selEnd - selStart, 2) + " s", sel.withHeight (14.0f).translated (4.0f, 2.0f), juce::Justification::left);
            }
            if (pasteAt >= 0.0 && timeToX (pasteAt) >= x0)
            {
                g.setColour (col::learn.withAlpha (0.8f));
                const float xp = timeToX (pasteAt);
                g.drawVerticalLine ((int) xp, (float) content.getY(), (float) getHeight());
            }

            // tête de lecture
            const float px = timeToX (session.timecode.getPositionSeconds());
            if (px >= x0)
            {
                g.setColour (col::red);
                g.drawVerticalLine ((int) px, (float) ruler.getY(), (float) getHeight());
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            dragLane = -1; dragPoint = -1; dragCue = -1;
            grabKeyboardFocus();
            const double t = snap (xToTime ((float) e.x));
            if (e.x > headerW && e.y >= toolbarH + rulerH && ! e.mods.isPopupMenu() && (selectTool.getToggleState() || e.mods.isShiftDown()))
            {
                selecting = true;
                selAnchor = juce::jmax (0.0, t);
                selStart = selEnd = selAnchor;
                selFromCues = isCueRow (e.y);
                selLaneA = selLaneB = selFromCues ? -1 : laneAt (e.y);
                pasteAt = selAnchor;
                repaint();
                return;
            }
            if (e.x > headerW && e.y >= toolbarH + rulerH) pasteAt = juce::jmax (0.0, t);
            const int lane = laneAt (e.y);
            const juce::ScopedLock sl (session.automation->lock);
            auto& lanes = session.automation->lanes;

            if (e.y >= toolbarH && e.y < toolbarH + rulerH && e.x > headerW)
            {
                if (session.timecode.getSource() == TimecodeManager::Source::internal) session.timecode.locate (t);
                return;
            }

            if (isCueRow (e.y))
            {
                auto& cues = session.automation->cues;
                for (size_t i = 0; i < cues.size(); ++i)
                    if (std::abs (timeToX (cues[i].time) - (float) e.x) < 8.0f)
                    {
                        if (e.mods.isPopupMenu()) { cueMenu ((int) i); return; }
                        dragCue = (int) i;
                        return;
                    }
                return;
            }

            if (lane < 0) return;
            auto& l = lanes[(size_t) lane];
            if (e.x < headerW)
            {
                if (e.mods.isPopupMenu() || e.getNumberOfClicks() == 1) laneMenu (lane);
                return;
            }
            const auto curve = laneCurveArea (lane);
            for (size_t i = 0; i < l.points.size(); ++i)
            {
                const auto pt = juce::Point<float> (timeToX (l.points[i].time), curve.getBottom() - l.points[i].value * curve.getHeight());
                if (pt.getDistanceFrom (e.position) < 7.0f)
                {
                    if (e.mods.isPopupMenu() || e.getNumberOfClicks() > 1) { l.points.erase (l.points.begin() + (long) i); session.markDirty(); repaint(); return; }
                    dragLane = lane; dragPoint = (int) i;
                    return;
                }
            }
            if (! e.mods.isPopupMenu())
            {
                const float v = juce::jlimit (0.0f, 1.0f, (curve.getBottom() - (float) e.y) / curve.getHeight());
                l.addPoint (t, v);
                for (size_t i = 0; i < l.points.size(); ++i) if (std::abs (l.points[i].time - t) < 1.0e-6) dragPoint = (int) i;
                dragLane = lane;
                session.markDirty();
                repaint();
            }
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (selecting)
            {
                const double t = juce::jmax (0.0, snap (xToTime ((float) e.x)));
                selStart = juce::jmin (selAnchor, t); selEnd = juce::jmax (selAnchor, t);
                const int l = laneAt (e.y);
                if (! selFromCues && l >= 0) { selLaneA = juce::jmin (selLaneA < 0 ? l : selLaneA, l); selLaneB = juce::jmax (selLaneB, l); }
                if (selFromCues && l >= 0) selLaneB = juce::jmax (selLaneB, l);
                repaint();
                return;
            }
            const juce::ScopedLock sl (session.automation->lock);
            if (dragCue >= 0 && dragCue < (int) session.automation->cues.size())
            {
                session.automation->cues[(size_t) dragCue].time = juce::jmax (0.0, snap (xToTime ((float) e.x)));
                session.markDirty();
                repaint();
                return;
            }
            if (dragLane < 0 || dragLane >= (int) session.automation->lanes.size()) return;
            auto& l = session.automation->lanes[(size_t) dragLane];
            if (dragPoint < 0 || dragPoint >= (int) l.points.size()) return;
            const auto curve = laneCurveArea (dragLane);
            auto& pt = l.points[(size_t) dragPoint];
            const double lo = dragPoint > 0 ? l.points[(size_t) dragPoint - 1].time + 0.001 : 0.0;
            const double hi = dragPoint + 1 < (int) l.points.size() ? l.points[(size_t) dragPoint + 1].time - 0.001 : 1.0e9;
            pt.time = juce::jlimit (lo, hi, snap (xToTime ((float) e.x)));
            pt.value = juce::jlimit (0.0f, 1.0f, (curve.getBottom() - (float) e.y) / curve.getHeight());
            session.markDirty();
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (selecting) { selecting = false; if (selEnd - selStart < 1.0e-3) selStart = selEnd = 0.0; repaint(); }
            if (dragCue >= 0) session.automation->sortCues();
            dragCue = dragLane = dragPoint = -1;
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            const int l = e.x > headerW ? laneAt (e.y) : -1;
            if (l != hoverLane || l >= 0) { hoverLane = l; hoverPos = e.position; repaint(); }
        }
        void mouseExit (const juce::MouseEvent&) override { hoverLane = -1; repaint(); }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
        {
            if (laneBar.isVisible() && e.x < headerW && e.y >= lanesTop())   // molette sur les noms des pistes : défilement vertical
            {
                laneScroll -= juce::roundToInt (w.deltaY * 200.0f);
                updateLaneBar();
            }
            else if (e.mods.isCommandDown() || e.mods.isCtrlDown())
            {
                const double anchor = xToTime ((float) e.x);
                viewLength = juce::jlimit (2.0, 6 * 3600.0, viewLength * (w.deltaY > 0 ? 0.8 : 1.25));
                viewStart = juce::jmax (0.0, anchor - (e.x - headerW) / (double) juce::jmax (1, getWidth() - headerW) * viewLength);
            }
            else viewStart = juce::jmax (0.0, viewStart - (w.deltaY + w.deltaX) * viewLength * 0.2);
            repaint();
        }

        bool isLiveAllowedAt (juce::Point<int> p) const
        {
            for (auto* b : std::initializer_list<const juce::Component*> { &playBtn, &followBtn, &zoomIn, &zoomOut })
                if (screenHit (*b, p)) return true;
            const auto local = getLocalPoint (nullptr, p);
            return isShowing() && local.y >= toolbarH && local.y < toolbarH + rulerH && local.x > headerW;   // règle : se déplacer
        }

        void addCue()
        {
            int idx = snaps.getSelectedIndex();
            if (idx < 0) idx = session.currentSnapshot;
            if (! juce::isPositiveAndBelow (idx, (int) session.snapshots.size()))
            {
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Cue", BAL_TR ("Créez et sélectionnez d'abord un snapshot."));
                return;
            }
            Cue c;
            c.time = session.timecode.getPositionSeconds();
            c.snapshotId = session.snapshots[(size_t) idx].id;
            c.name = "Cue " + juce::String ((int) session.automation->cues.size() + 1);
            {
                const juce::ScopedLock sl (session.automation->lock);
                session.automation->cues.push_back (c);
            }
            session.automation->sortCues();
            session.markDirty();
            repaint();
        }

    private:
        void addLane (const ControlTarget& t)
        {
            {
                const juce::ScopedLock sl (session.automation->lock);
                for (auto& l : session.automation->lanes) if (l.target == t) return;   // déjà présente
                AutomationLane l; l.target = t;
                // point de départ = valeur actuelle : la piste ne change rien tant qu'on ne la modifie pas
                l.addPoint (juce::jmax (0.0, session.timecode.getPositionSeconds()), session.getTargetValue (t));
                session.automation->lanes.push_back (l);
            }
            session.markDirty();
            repaint();
        }

        void showAddLaneMenu()
        {
            juce::PopupMenu m;
            std::vector<ControlTarget> targets;
            auto item = [&] (juce::PopupMenu& menu, const ControlTarget& t, const juce::String& label)
            {
                targets.push_back (t);
                menu.addItem ((int) targets.size(), label);
            };
            for (auto& rack : session.getAllRacksOrdered())
            {
                juce::PopupMenu rm;
                ControlTarget rt; rt.rackId = rack->getId();
                rt.type = ControlTarget::Type::rackInGain;  item (rm, rt, BAL_TR ("Volume d'entrée du rack"));
                rt.type = ControlTarget::Type::rackOutGain; item (rm, rt, BAL_TR ("Volume de sortie du rack"));
                rt.type = ControlTarget::Type::rackMute;    item (rm, rt, BAL_TR ("Mute du rack"));
                for (auto& slot : rack->getSlots())
                {
                    juce::PopupMenu sm;
                    ControlTarget st; st.slotId = slot->getId(); st.rackId = rack->getId();
                    juce::PopupMenu bal;
                    st.type = ControlTarget::Type::slotBypass;  item (bal, st, "Bypass");
                    st.type = ControlTarget::Type::slotMute;    item (bal, st, "Mute");
                    st.type = ControlTarget::Type::slotInGain;  item (bal, st, BAL_TR ("Gain d'entrée"));
                    st.type = ControlTarget::Type::slotOutGain; item (bal, st, BAL_TR ("Gain de sortie"));
                    st.type = ControlTarget::Type::slotMix;     item (bal, st, "Dry / wet");
                    sm.addSubMenu (BAL_TR ("Réglages BAL du slot"), bal);
                    sm.addSeparator();
                    // tous les paramètres du plugin (sous-menus de 40 si le plugin en a beaucoup)
                    const int np = slot->getNumParameters();
                    st.type = ControlTarget::Type::slotParam;
                    if (np <= 40)
                        for (int i = 0; i < np; ++i) { st.param = i; item (sm, st, slot->getParameterName (i)); }
                    else
                        for (int a = 0; a < np; a += 40)
                        {
                            juce::PopupMenu part;
                            for (int i = a; i < juce::jmin (np, a + 40); ++i) { st.param = i; item (part, st, slot->getParameterName (i)); }
                            sm.addSubMenu (BAL_TR ("Paramètres ") + juce::String (a + 1) + juce::String::fromUTF8 ("–") + juce::String (juce::jmin (np, a + 40)), part);
                        }
                    rm.addSubMenu (slot->getName(), sm, slot->isLoaded());
                }
                m.addSubMenu (rack->name, rm);
            }
            if (targets.empty()) m.addItem (-1, BAL_TR ("(aucun rack)"), false);
            juce::Component::SafePointer<Timeline> safe (this);
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addLaneBtn), [safe, targets] (int r)
            {
                if (safe != nullptr && r > 0 && r <= (int) targets.size()) safe->addLane (targets[(size_t) r - 1]);
            });
        }

        int toolbarH = 42;
        juce::TextButton addLaneBtn { "+ Automation" }, addLastBtn { BAL_TR ("+ Dernier touché") };
        int hoverLane = -1;
        juce::Point<float> hoverPos;

        bool hasSelection() const { return selEnd - selStart > 1.0e-3; }

        double gridStep() const
        {
            switch (grid.getSelectedId())
            {
                case 2:  return 1.0 / juce::jmax (1.0, session.timecode.getFps());
                case 3:  return 0.1;
                case 4:  return 0.5;
                case 5:  return 1.0;
                case 6:  return 5.0;
                case 7:  return 10.0;
                default: return 0.0;
            }
        }
        double snap (double t) const
        {
            const double gs = gridStep();
            return gs > 0.0 ? std::round (t / gs) * gs : t;
        }
        bool laneInSelection (int lane) const
        {
            if (selLaneA < 0 && ! selFromCues) return true;       // pas de piste précise : toutes
            if (selFromCues && selLaneB < 0) return false;
            const int a = selFromCues ? 0 : selLaneA;
            return lane >= a && lane <= selLaneB;
        }

        void copySelection (bool cut)
        {
            if (! hasSelection()) return;
            clip = {};
            clip.length = selEnd - selStart;
            {
                const juce::ScopedLock sl (session.automation->lock);
                auto& lanes = session.automation->lanes;
                for (int li = 0; li < (int) lanes.size(); ++li)
                {
                    if (! laneInSelection (li) || lanes[(size_t) li].points.empty()) continue;
                    ClipLane cl; cl.target = lanes[(size_t) li].target;
                    // valeurs aux bords : la portion collée garde exactement sa forme
                    cl.points.push_back ({ 0.0, lanes[(size_t) li].valueAt (selStart) });
                    for (auto& p : lanes[(size_t) li].points)
                        if (p.time > selStart && p.time < selEnd) cl.points.push_back ({ p.time - selStart, p.value });
                    cl.points.push_back ({ clip.length, lanes[(size_t) li].valueAt (selEnd) });
                    clip.lanes.push_back (cl);
                }
                if (selFromCues)
                    for (auto& c : session.automation->cues)
                        if (c.time >= selStart && c.time < selEnd) { auto cc = c; cc.time -= selStart; clip.cues.push_back (cc); }
            }
            if (cut) deleteSelection();
            pasteAt = selEnd;
            repaint();
        }

        void deleteSelection()
        {
            if (! hasSelection()) return;
            {
                const juce::ScopedLock sl (session.automation->lock);
                auto& lanes = session.automation->lanes;
                for (int li = 0; li < (int) lanes.size(); ++li)
                {
                    if (! laneInSelection (li) || lanes[(size_t) li].points.empty()) continue;   // piste vide : elle le reste
                    auto& pts = lanes[(size_t) li].points;
                    const float va = lanes[(size_t) li].valueAt (selStart), vb = lanes[(size_t) li].valueAt (selEnd);
                    pts.erase (std::remove_if (pts.begin(), pts.end(), [this] (auto& p) { return p.time >= selStart && p.time <= selEnd; }), pts.end());
                    lanes[(size_t) li].addPoint (selStart, va);       // le reste de la courbe ne bouge pas
                    lanes[(size_t) li].addPoint (selEnd, vb);
                }
                if (selFromCues)
                {
                    auto& cues = session.automation->cues;
                    cues.erase (std::remove_if (cues.begin(), cues.end(), [this] (auto& c) { return c.time >= selStart && c.time < selEnd; }), cues.end());
                }
            }
            session.markDirty();
            repaint();
        }

        void paste()
        {
            if (clip.length <= 0.0) return;
            double at = pasteAt >= 0.0 ? pasteAt : session.timecode.getPositionSeconds();
            at = snap (at);
            {
                const juce::ScopedLock sl (session.automation->lock);
                auto& lanes = session.automation->lanes;
                for (auto& cl : clip.lanes)
                {
                    AutomationLane* dst = nullptr;
                    for (auto& l : lanes) if (l.target == cl.target) dst = &l;
                    if (dst == nullptr) { AutomationLane nl; nl.target = cl.target; lanes.push_back (nl); dst = &lanes.back(); }
                    auto& pts = dst->points;
                    const bool wasEmpty = pts.empty();
                    const float after = dst->valueAt (at + clip.length);
                    pts.erase (std::remove_if (pts.begin(), pts.end(), [&] (auto& p) { return p.time >= at && p.time <= at + clip.length; }), pts.end());
                    for (auto& p : cl.points) dst->addPoint (at + p.time, p.value);
                    if (! wasEmpty) dst->addPoint (at + clip.length + 0.005, after);
                }
                for (auto c : clip.cues) { c.id = nextObjectId(); c.time += at; session.automation->cues.push_back (c); }
            }
            session.automation->sortCues();
            selStart = at; selEnd = at + clip.length;
            pasteAt = selEnd;
            session.markDirty();
            repaint();
        }

        struct ClipLane { ControlTarget target; std::vector<AutomationPoint> points; };
        struct Clip { double length = 0.0; std::vector<ClipLane> lanes; std::vector<Cue> cues; } clip;
        double selStart = 0.0, selEnd = 0.0, selAnchor = 0.0, pasteAt = -1.0;
        int selLaneA = -1, selLaneB = -1;
        bool selecting = false, selFromCues = false;
        IconButton selectTool { Icon::grid, BAL_TR ("Sélection") };
        juce::ComboBox grid;
        juce::TextButton copyBtn { BAL_TR ("Copier") }, cutBtn { BAL_TR ("Couper") }, pasteBtn { BAL_TR ("Coller") }, delBtn { BAL_TR ("Effacer") };

        void cueMenu (int i)
        {
            juce::PopupMenu m;
            Cue c;
            {
                const juce::ScopedLock sl (session.automation->lock);
                c = session.automation->cues[(size_t) i];
            }
            m.addSectionHeader (TimecodeFrame::fromSeconds (c.time + session.timecode.offsetSeconds.load(), session.timecode.getFps()).toString());
            m.addItem (1, BAL_TR ("Actif"), true, c.enabled);
            m.addItem (2, BAL_TR ("Modifier…"));
            m.addItem (3, BAL_TR ("Supprimer"));
            branding::addToMenu (m);
            m.showMenuAsync ({}, [this, i] (int r)
            {
                if (r == 0) return;
                if (r == 2) { editCue (i); return; }
                const juce::ScopedLock sl (session.automation->lock);
                if (i >= (int) session.automation->cues.size()) return;
                if (r == 1) session.automation->cues[(size_t) i].enabled = ! session.automation->cues[(size_t) i].enabled;
                if (r == 3) session.automation->cues.erase (session.automation->cues.begin() + i);
                session.markDirty();
                repaint();
            });
        }

        void editCue (int i)
        {
            Cue c;
            {
                const juce::ScopedLock sl (session.automation->lock);
                if (i >= (int) session.automation->cues.size()) return;
                c = session.automation->cues[(size_t) i];
            }
            auto* w = new juce::AlertWindow (BAL_TR ("Modifier le cue"), BAL_TR ("Timecode (hh:mm:ss:ff) et nom"), juce::MessageBoxIconType::NoIcon);
            w->addTextEditor ("tc", TimecodeFrame::fromSeconds (c.time + session.timecode.offsetSeconds.load(), session.timecode.getFps()).toString(), "Timecode");
            w->addTextEditor ("name", c.name, BAL_TR ("Nom"));
            juce::StringArray snapNames;
            for (auto& s : session.snapshots) snapNames.add (s.name);
            w->addComboBox ("snap", snapNames, "Snapshot");
            if (auto* cb = w->getComboBoxComponent ("snap")) cb->setSelectedItemIndex (juce::jmax (0, session.indexOfSnapshotId (c.snapshotId)));
            w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
            w->addButton (BAL_TR ("Annuler"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
            w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w, i] (int r)
            {
                if (r != 1) return;
                double secs = 0;
                const juce::ScopedLock sl (session.automation->lock);
                if (i >= (int) session.automation->cues.size()) return;
                auto& cue = session.automation->cues[(size_t) i];
                if (TimecodeFrame::parse (w->getTextEditorContents ("tc"), session.timecode.getFps(), secs))
                    cue.time = juce::jmax (0.0, secs - session.timecode.offsetSeconds.load());
                cue.name = w->getTextEditorContents ("name");
                if (auto* cb = w->getComboBoxComponent ("snap"))
                    if (juce::isPositiveAndBelow (cb->getSelectedItemIndex(), (int) session.snapshots.size()))
                        cue.snapshotId = session.snapshots[(size_t) cb->getSelectedItemIndex()].id;
                std::sort (session.automation->cues.begin(), session.automation->cues.end(), [] (auto& a, auto& b) { return a.time < b.time; });
                session.markDirty();
                repaint();
            }), true);
        }

        void laneMenu (int lane)
        {
            juce::PopupMenu m;
            bool enabled;
            {
                const juce::ScopedLock sl (session.automation->lock);
                enabled = session.automation->lanes[(size_t) lane].enabled;
            }
            m.addItem (1, "Active", true, enabled);
            m.addItem (2, BAL_TR ("Effacer tous les points"));
            m.addItem (3, BAL_TR ("Supprimer la piste"));
            branding::addToMenu (m);
            m.showMenuAsync ({}, [this, lane] (int r)
            {
                const juce::ScopedLock sl (session.automation->lock);
                if (r == 0 || lane >= (int) session.automation->lanes.size()) return;
                auto& l = session.automation->lanes[(size_t) lane];
                if (r == 1) l.enabled = ! l.enabled;
                if (r == 2) l.points.clear();
                if (r == 3) session.automation->lanes.erase (session.automation->lanes.begin() + lane);
                session.markDirty();
                repaint();
            });
        }

        static double niceStep (double raw)
        {
            for (double s : { 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0, 120.0, 300.0, 600.0, 900.0, 1800.0, 3600.0 })
                if (s >= raw) return s;
            return 3600.0;
        }

        float timeToX (double t) const { return (float) headerW + (float) ((t - viewStart) / viewLength) * (float) (getWidth() - headerW); }
        double xToTime (float x) const { return viewStart + (x - (float) headerW) / (float) juce::jmax (1, getWidth() - headerW) * viewLength; }
        bool isCueRow (int y) const    { return y >= toolbarH + rulerH && y < toolbarH + rulerH + cueH; }
        int laneAt (int y) const
        {
            const int top = toolbarH + rulerH + cueH;
            if (y < top) return -1;
            const int l = (y - top + laneScroll) / laneH;
            return l < (int) session.automation->lanes.size() ? l : -1;
        }
        juce::Rectangle<float> laneCurveArea (int lane) const
        {
            const int top = lanesTop() + lane * laneH - laneScroll;
            return juce::Rectangle<int> (headerW, top, getWidth() - headerW, laneH).reduced (0, 6).toFloat();
        }

        int lanesTop() const { return toolbarH + rulerH + cueH; }
        juce::ScrollBar laneBar { true };
        int laneScroll = 0;
        static constexpr int headerW = 200, rulerH = 24, cueH = 28, laneH = 52;
        Session& session;
        SnapshotPanel& snaps;
        double viewStart = 0.0, viewLength = 120.0;
        int dragLane = -1, dragPoint = -1, dragCue = -1;
        juce::TextButton recBtn { "REC automation" }, playBtn { BAL_TR ("Lecture automation") }, followBtn { BAL_TR ("Suivre") },
                         addCueBtn { BAL_TR ("+ Cue (snapshot sélect.)") }, zoomIn { "Zoom +" }, zoomOut { "Zoom -" };
    };

    //==========================================================================
    class TimelinePanel::Mappings : public juce::Component, private juce::ListBoxModel
    {
    public:
        explicit Mappings (Session& s) : session (s)
        {
            list.setModel (this);
            list.setRowHeight (24);
            addAndMakeVisible (list);
            clearBtn.onClick = [this]
            {
                if (blockedByLiveLock (&clearBtn)) return;
                juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, "Mappings", BAL_TR ("Supprimer tous les mappings MIDI et OSC ?"),
                    BAL_TR ("Supprimer"), BAL_TR ("Annuler"), nullptr, juce::ModalCallbackFunction::create ([this] (int r)
                    {
                        if (r != 1) return;
                        session.control->midiMappings.clear();
                        session.control->oscMappings.clear();
                        session.markDirty();
                        refresh();
                    }));
            };
            addAndMakeVisible (clearBtn);
            help.setText (BAL_TR ("Clic droit sur n'importe quel bouton ou potard > MIDI / OSC Learn. Clic droit sur une ligne pour la supprimer."),
                          juce::dontSendNotification);
            help.setColour (juce::Label::textColourId, col::dim);
            addAndMakeVisible (help);
        }

        void refresh()
        {
            const int n = (int) (session.control->midiMappings.size() + session.control->oscMappings.size());
            if (n != lastCount) { lastCount = n; list.updateContent(); }
            list.repaint();
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (4);
            auto bar = r.removeFromTop (34);
            clearBtn.setBounds (bar.removeFromRight (140));
            help.setBounds (bar);
            list.setBounds (r);
        }

    private:
        int getNumRows() override { return (int) (session.control->midiMappings.size() + session.control->oscMappings.size()); }

        void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool sel) override
        {
            if (sel) g.fillAll (col::accent.withAlpha (0.2f));
            juce::String src, dst;
            const int nm = (int) session.control->midiMappings.size();
            if (row < nm) { auto& m = session.control->midiMappings[(size_t) row]; src = "MIDI  " + m.describeSource() + (m.toggle ? BAL_TR ("  [bascule]") : ""); dst = session.describeTarget (m.target); }
            else if (row - nm < (int) session.control->oscMappings.size()) { auto& m = session.control->oscMappings[(size_t) (row - nm)]; src = "OSC  " + m.address; dst = session.describeTarget (m.target); }
            g.setColour (col::learn);
            g.setFont (12.0f);
            g.drawText (src, 8, 0, w / 3, h, juce::Justification::centredLeft);
            g.setColour (col::text);
            g.drawText (juce::String::fromUTF8 ("\xe2\x80\xba  ") + dst, w / 3, 0, w * 2 / 3 - 8, h, juce::Justification::centredLeft);
        }

        void listBoxItemClicked (int row, const juce::MouseEvent& e) override
        {
            if (! e.mods.isPopupMenu()) return;
            if (blockedByLiveLock (&list)) return;
            juce::PopupMenu m;
            m.addItem (1, BAL_TR ("Supprimer ce mapping"));
            branding::addToMenu (m);
            m.showMenuAsync ({}, [this, row] (int r)
            {
                if (r != 1) return;
                const int nm = (int) session.control->midiMappings.size();
                if (row < nm) session.control->midiMappings.erase (session.control->midiMappings.begin() + row);
                else if (row - nm < (int) session.control->oscMappings.size()) session.control->oscMappings.erase (session.control->oscMappings.begin() + (row - nm));
                session.markDirty();
                refresh();
            });
        }

        Session& session;
        juce::ListBox list;
        juce::TextButton clearBtn { BAL_TR ("Tout supprimer") };
        juce::Label help;
        int lastCount = -1;
    };


    //==========================================================================
    /** Latence et charge CPU par chaîne, par moteur et au total. */
    class TimelinePanel::Performance : public juce::Component
    {
    public:
        explicit Performance (Session& s) : session (s) {}

        void paint (juce::Graphics& g) override
        {
            g.fillAll (col::bg);
            auto r = getLocalBounds().reduced (10, 6);
            const int rowH = 22;
            const int cName = 220, cEng = 120, cLat = 150, cTot = 170, cCpu = 260;

            auto header = r.removeFromTop (rowH);
            g.setColour (col::dim);
            g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            int x = header.getX();
            for (auto [w, t] : { std::pair<int, juce::String> { cName, BAL_TR ("CHAÎNE") }, { cEng, BAL_TR ("MOTEUR") }, { cLat, BAL_TR ("LATENCE CHAÎNE") },
                                 { cTot, BAL_TR ("LATENCE ENTRÉE › SORTIE") }, { cCpu, BAL_TR ("CHARGE CPU (TEMPS RÉEL)") } })
            {
                g.drawText (t, x, header.getY(), w, rowH, juce::Justification::centredLeft);
                x += w;
            }

            float totalChains = 0.0f;
            int worstTotal = 0; double worstSr = 48000.0;
            for (auto& rack : session.getAllRacksOrdered())
            {
                auto row = r.removeFromTop (rowH);
                auto* e = session.findEngine (rack->engineId);
                const double sr = juce::jmax (1.0, rack->getSampleRate());
                const int lat = rack->getTotalLatencySamples();
                const int dev = e ? e->getDeviceLatencySamples() : 0;
                const float cpu = rack->cpuLoad.load();
                totalChains += cpu;
                if (lat + dev > worstTotal) { worstTotal = lat + dev; worstSr = sr; }
                x = row.getX();
                g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
                g.setColour (col::text);
                g.drawText (rack->name, x, row.getY(), cName - 6, rowH, juce::Justification::centredLeft); x += cName;
                g.setFont (juce::FontOptions (12.0f));
                g.setColour (col::dim);
                g.drawText (e ? e->name : juce::String ("?"), x, row.getY(), cEng, rowH, juce::Justification::centredLeft); x += cEng;
                g.setColour (lat > 0 ? col::yellow : col::text);
                g.drawText (juce::String (lat * 1000.0 / sr, 2) + " ms  (" + juce::String (lat) + BAL_TR (" éch.)"), x, row.getY(), cLat, rowH, juce::Justification::centredLeft); x += cLat;
                g.setColour (col::text);
                g.drawText (juce::String ((lat + dev) * 1000.0 / sr, 2) + " ms", x, row.getY(), cTot, rowH, juce::Justification::centredLeft); x += cTot;
                drawBar (g, { x, row.getY() + 4, cCpu - 70, rowH - 8 }, cpu);
                g.drawText (juce::String (cpu * 100.0f, 1) + " %", x + cCpu - 66, row.getY(), 60, rowH, juce::Justification::centredRight);
                g.setColour (col::line);
                g.drawHorizontalLine (row.getBottom(), (float) r.getX(), (float) r.getRight());
            }

            r.removeFromTop (8);
            g.setFont (juce::FontOptions (12.0f));
            float player = 0.0f;
            for (auto* e : session.getEngines())
            {
                auto row = r.removeFromTop (rowH);
                const float racks = e->getRacksCpuLoad(), pl = session.player->getCpuLoad (e->getId());
                player += pl;
                const double sr = juce::jmax (1.0, e->getSampleRate());
                g.setColour (col::accent);
                g.drawText (e->name + BAL_TR ("  ·  E/S ") + juce::String (e->getDeviceLatencySamples() * 1000.0 / sr, 1) + BAL_TR (" ms  ·  racks ")
                            + juce::String (racks * 100.0f, 1) + BAL_TR (" %  ·  lecteur ") + juce::String (pl * 100.0f, 1) + BAL_TR (" %  ·  callback complet ")
                            + juce::String (e->getCpuUsage() * 100.0, 1) + " %", row, juce::Justification::centredLeft);
            }
            r.removeFromTop (4);
            auto tot = r.removeFromTop (rowH + 4);
            g.setColour (col::text);
            g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
            const float sys = SystemLoad::get().update();
            g.drawText (BAL_TR ("TOTAL  ·  chaînes ") + juce::String (totalChains * 100.0f, 1) + BAL_TR (" %  ·  lecteur ") + juce::String (player * 100.0f, 1)
                        + BAL_TR (" %  ·  latence max E›S ") + juce::String (worstTotal * 1000.0 / worstSr, 2) + " ms"
                        + juce::String::fromUTF8 ("  ·  CPU ") + systemName() + " " + (sys < 0.0f ? juce::String ("?") : juce::String (juce::roundToInt (sys * 100.0f))) + " %",
                        tot, juce::Justification::centredLeft);
            g.setColour (col::dim);
            g.setFont (juce::FontOptions (11.0f));
            g.drawFittedText ((BAL_TR ("Charge = temps de traitement / durée d'un bloc audio (100 % = décrochage). Pour un plugin en sandbox, c'est le temps ") + BAL_TR ("d'aller-retour vers son process. Latence E›S = latence du périphérique (entrée + sortie, buffers compris) + latence de la chaîne.")),
                              r.removeFromTop (34), juce::Justification::topLeft, 2);
        }

        static void drawBar (juce::Graphics& g, juce::Rectangle<int> b, float v)
        {
            g.setColour (juce::Colours::black.withAlpha (0.5f));
            g.fillRect (b);
            g.setColour (v > 0.7f ? col::red : v > 0.4f ? col::yellow : col::green);
            g.fillRect (b.withWidth ((int) (b.getWidth() * juce::jlimit (0.0f, 1.0f, v))));
        }

    private:
        Session& session;
    };

    //==========================================================================
    TimelinePanel::TimelinePanel (Session& s, SnapshotPanel& snaps) : session (s)
    {
        timeline = new Timeline (s, snaps);
        mappings = new Mappings (s);
        logView = new juce::TextEditor();
        logView->setMultiLine (true);
        logView->setReadOnly (true);
        logView->setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain));
        tabs.addTab ("Timeline & cues", col::bg, timeline, true);
        tabs.addTab (BAL_TR ("Mappings MIDI / OSC"), col::bg, mappings, true);
        performance = new Performance (s);
        tabs.addTab (BAL_TR ("Performances (latence / CPU)"), col::bg, performance, true);
        tabs.addTab (BAL_TR ("Journal"), col::bg, logView, true);
        tabs.setTabBarDepth (34);
        addAndMakeVisible (tabs);
    }

    TimelinePanel::~TimelinePanel() = default;

    void TimelinePanel::refresh()
    {
        if (tabs.getCurrentTabIndex() == 0) timeline->refresh();
        if (tabs.getCurrentTabIndex() == 1) mappings->refresh();
        if (tabs.getCurrentTabIndex() == 2 && ++perfTick % 6 == 0) performance->repaint();
    }

    void TimelinePanel::log (const juce::String& line)
    {
        if (++logLines > 3000)   // une tournée entière sans fermer BAL : on ne garde que la fin
        {
            const auto lines = juce::StringArray::fromLines (logView->getText());
            logView->setText (lines.joinIntoString ("\n", juce::jmax (0, lines.size() - 1500)), false);
            logLines = 1500;
        }
        logView->moveCaretToEnd();
        logView->insertTextAtCaret (line + "\n");
    }

    void TimelinePanel::resized() { tabs.setBounds (getLocalBounds()); }
}

namespace bal::ui
{
    bool TimelinePanel::isLiveAllowedAt (juce::Point<int> p) const
    {
        if (screenHit (tabs.getTabbedButtonBar(), p)) return true;
        const int t = tabs.getCurrentTabIndex();
        if (t >= 2) return true;                                         // performances, journal : lecture seule
        if (t == 0 && timeline != nullptr) return timeline->isLiveAllowedAt (p);
        return false;
    }
}
