#include "../BalBranding.h"
#include "SnapshotPanel.h"

namespace bal::ui
{
    SnapshotPanel::SnapshotPanel (Session& s)
        : session (s), prevBtn (s, BAL_TR ("PRÉCÉDENT")), nextBtn (s, BAL_TR ("SUIVANT"))
    {
        list.setModel (this);
        list.setRowHeight (30);
        list.setColour (juce::ListBox::backgroundColourId, col::panel);
        addAndMakeVisible (list);

        storeBtn.onClick = [this]
        {
            session.storeSnapshot ({});
            refresh();
            list.selectRow (session.currentSnapshot);
        };
        updateBtn.onClick = [this]
        {
            const int i = list.getSelectedRow();
            if (i < 0) return;
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, BAL_TR ("Mettre à jour"),
                BAL_TR ("Remplacer le contenu de « ") + session.snapshots[(size_t) i].name + BAL_TR (" » par l'état actuel ?"), BAL_TR ("Remplacer"), BAL_TR ("Annuler"), nullptr,
                juce::ModalCallbackFunction::create ([this, i] (int r) { if (r == 1) session.updateSnapshot (i); }));
        };
        recallBtn.onClick = [this] { session.recallSnapshot (list.getSelectedRow()); };
        renameBtn.onClick = [this] { rename (list.getSelectedRow()); };
        deleteBtn.onClick = [this]
        {
            const int i = list.getSelectedRow();
            if (i < 0) return;
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Supprimer"),
                BAL_TR ("Supprimer le snapshot « ") + session.snapshots[(size_t) i].name + BAL_TR (" » ?"), BAL_TR ("Supprimer"), BAL_TR ("Annuler"), nullptr,
                juce::ModalCallbackFunction::create ([this, i] (int r) { if (r == 1) { session.deleteSnapshot (i); refresh(); } }));
        };
        upBtn.onClick = [this]
        {
            const int i = list.getSelectedRow();
            if (i <= 0) return;
            std::swap (session.snapshots[(size_t) i], session.snapshots[(size_t) i - 1]);
            if (session.currentSnapshot == i) session.currentSnapshot = i - 1; else if (session.currentSnapshot == i - 1) session.currentSnapshot = i;
            session.markDirty(); list.selectRow (i - 1); list.updateContent(); list.repaint();
        };
        downBtn.onClick = [this]
        {
            const int i = list.getSelectedRow();
            if (i < 0 || i >= (int) session.snapshots.size() - 1) return;
            std::swap (session.snapshots[(size_t) i], session.snapshots[(size_t) i + 1]);
            if (session.currentSnapshot == i) session.currentSnapshot = i + 1; else if (session.currentSnapshot == i + 1) session.currentSnapshot = i;
            session.markDirty(); list.selectRow (i + 1); list.updateContent(); list.repaint();
        };
        statesToggle.onClick = [this]
        {
            const int i = list.getSelectedRow();
            if (i >= 0) { session.snapshots[(size_t) i].recallPluginStates = statesToggle.getToggleState(); session.markDirty(); }
        };

        prevBtn.target.type = ControlTarget::Type::snapshotPrev;
        nextBtn.target.type = ControlTarget::Type::snapshotNext;
        prevBtn.onClick = [this] { session.setTargetValue (prevBtn.target, 1.0f, Session::ChangeSource::ui); };
        nextBtn.onClick = [this] { session.setTargetValue (nextBtn.target, 1.0f, Session::ChangeSource::ui); };
        setButtonStyle (nextBtn, "go");
        setButtonStyle (storeBtn, "primary");
        prevBtn.setTooltip (BAL_TR ("Clic droit : MIDI/OSC learn"));
        nextBtn.setTooltip (BAL_TR ("Clic droit : MIDI/OSC learn  ·  clavier : Page suivante / flèche droite"));

        for (auto* b : { &storeBtn, &updateBtn, &recallBtn, &renameBtn, &deleteBtn, &upBtn, &downBtn })
            addAndMakeVisible (b);
        setLearnable (recallBtn);
        addAndMakeVisible (statesToggle);
        addAndMakeVisible (prevBtn);
        addAndMakeVisible (nextBtn);
    }

    void SnapshotPanel::refresh()
    {
        if ((int) session.snapshots.size() != lastCount || session.currentSnapshot != lastCurrent)
        {
            lastCount = (int) session.snapshots.size();
            lastCurrent = session.currentSnapshot;
            list.updateContent();
            list.repaint();
        }
        {
            const int c = session.currentSnapshot;
            const auto cur = juce::isPositiveAndBelow (c, (int) session.snapshots.size()) ? session.snapshots[(size_t) c].notes : juce::String();
            const int ni = c + 1;
            const auto nxt = juce::isPositiveAndBelow (ni, (int) session.snapshots.size()) && session.snapshots[(size_t) ni].notes.isNotEmpty()
                               ? session.snapshots[(size_t) ni].name + " : " + session.snapshots[(size_t) ni].notes : juce::String();
            if (cur != currentNote || nxt != nextNote) { currentNote = cur; nextNote = nxt; resized(); repaint(); list.repaint(); }
        }
        const int i = list.getSelectedRow();
        statesToggle.setEnabled (i >= 0);
        if (i >= 0 && i < (int) session.snapshots.size())
            statesToggle.setToggleState (session.snapshots[(size_t) i].recallPluginStates, juce::dontSendNotification);
    }

    int SnapshotPanel::getNumRows() { return (int) session.snapshots.size(); }

    void SnapshotPanel::paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected)
    {
        if (row >= (int) session.snapshots.size()) return;
        const bool current = row == session.currentSnapshot;
        if (current) { g.setColour (col::accent.withAlpha (0.16f)); g.fillRect (0, 0, w, h); g.setColour (col::accent); g.fillRect (0, 0, 3, h); }
        if (selected) { g.setColour (col::accent.withAlpha (0.25f)); g.fillRect (0, 0, w, h); }
        g.setColour (col::dim);
        g.setFont (juce::FontOptions (12.0f));
        g.drawText (juce::String (row + 1), 6, 0, 28, h, juce::Justification::centredLeft);
        g.setColour (col::text);
        g.setFont (juce::FontOptions (14.0f, current ? juce::Font::bold : juce::Font::plain));
        const auto& sn = session.snapshots[(size_t) row];
        g.drawText (sn.name, 34, 0, w - 60, h, juce::Justification::centredLeft);
        if (sn.notes.isNotEmpty())
        {
            const int nameW = juce::roundToInt (textWidth (g.getCurrentFont(), sn.name)) + 12;
            g.setColour (col::yellow.withAlpha (0.85f));
            g.setFont (juce::FontOptions (12.0f));
            g.drawText (juce::String (juce::CharPointer_UTF8 ("\xe2\x9c\x8e ")) + sn.notes.replaceCharacters ("\r\n", "  "),
                        34 + nameW, 0, w - 60 - nameW, h, juce::Justification::centredLeft, true);
        }
        ControlTarget t; t.type = ControlTarget::Type::snapshotRecall; t.index = row;
        if (isTargetMapped (session, t)) { g.setColour (col::learn); g.fillEllipse ((float) w - 14, (float) h / 2 - 3, 6, 6); }
        g.setColour (col::line);
        g.drawHorizontalLine (h - 1, 0.0f, (float) w);
    }

    void SnapshotPanel::listBoxItemDoubleClicked (int row, const juce::MouseEvent&) { session.recallSnapshot (row); }

    void SnapshotPanel::listBoxItemClicked (int row, const juce::MouseEvent& e)
    {
        if (! e.mods.isPopupMenu()) { refresh(); return; }
        ControlTarget t; t.type = ControlTarget::Type::snapshotRecall; t.index = row;
        showTargetMenu (session, t, &list);
    }

    void SnapshotPanel::rename (int i)
    {
        if (i < 0) return;
        auto* w = new juce::AlertWindow (BAL_TR ("Nom et note du snapshot"), {}, juce::MessageBoxIconType::NoIcon);
        w->addTextEditor ("name", session.snapshots[(size_t) i].name, BAL_TR ("Nom"));
        w->addTextEditor ("notes", session.snapshots[(size_t) i].notes, BAL_TR ("Note (affichée en gros au rappel)"));
        w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton (BAL_TR ("Annuler"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
        w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w, i] (int r)
        {
            if (r == 1 && i < (int) session.snapshots.size())
            {
                session.snapshots[(size_t) i].name = w->getTextEditorContents ("name");
                session.snapshots[(size_t) i].notes = w->getTextEditorContents ("notes").trim();
                session.markDirty();
                list.repaint();
            }
        }), true);
    }

    void SnapshotPanel::paint (juce::Graphics& g)
    {
        auto r = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (col::panel);
        g.fillRoundedRectangle (r, 8.0f);
        g.setColour (col::line);
        g.drawRoundedRectangle (r, 8.0f, 1.0f);
        g.setColour (col::text);
        g.setFont (titleFont (20.0f));
        g.drawText ("SNAPSHOTS", 12, 6, getWidth() - 24, 22, juce::Justification::left);

        if (! noteArea.isEmpty())   // note du snapshot en cours (en gros) et du suivant
        {
            auto a = noteArea;
            g.setColour (col::yellow.withAlpha (0.16f));
            g.fillRoundedRectangle (a.toFloat(), 6.0f);
            g.setColour (col::yellow);
            g.fillRoundedRectangle (a.removeFromLeft (5).toFloat(), 2.5f);
            a = a.reduced (8, 4);
            if (currentNote.isNotEmpty())
            {
                g.setColour (col::text);
                g.setFont (titleFont (19.0f));
                g.drawFittedText (currentNote, a.removeFromTop (nextNote.isNotEmpty() ? a.getHeight() * 3 / 5 : a.getHeight()),
                                  juce::Justification::centredLeft, 2, 0.8f);
            }
            if (nextNote.isNotEmpty())
            {
                g.setColour (col::yellow.withAlpha (0.85f));
                g.setFont (juce::FontOptions (13.0f));
                g.drawFittedText (BAL_TR ("Ensuite : ") + nextNote, a, juce::Justification::centredLeft, 2, 0.8f);
            }
        }
    }

    void SnapshotPanel::resized()
    {
        auto r = getLocalBounds().reduced (8);
        r.removeFromTop (26);
        auto nav = r.removeFromTop (44);
        prevBtn.setBounds (nav.removeFromLeft (nav.getWidth() / 2).reduced (2));
        nextBtn.setBounds (nav.reduced (2));
        r.removeFromTop (6);
        noteArea = {};
        if (currentNote.isNotEmpty() || nextNote.isNotEmpty())
        {
            noteArea = r.removeFromTop (currentNote.isNotEmpty() && nextNote.isNotEmpty() ? 72 : 52).reduced (2, 0);
            r.removeFromTop (6);
        }

        auto buttons = r.removeFromBottom (96);
        auto row1 = buttons.removeFromTop (32), row2 = buttons.removeFromTop (32), row3 = buttons.removeFromTop (32);
        storeBtn.setBounds (row1.removeFromLeft (row1.getWidth() / 2).reduced (2));
        updateBtn.setBounds (row1.reduced (2));
        recallBtn.setBounds (row2.removeFromLeft (row2.getWidth() / 3).reduced (2));
        renameBtn.setBounds (row2.removeFromLeft (row2.getWidth() / 2).reduced (2));
        deleteBtn.setBounds (row2.reduced (2));
        upBtn.setBounds (row3.removeFromLeft (row3.getWidth() / 2).reduced (2));
        downBtn.setBounds (row3.reduced (2));
        statesToggle.setBounds (r.removeFromBottom (24));
        list.setBounds (r);
    }
}
