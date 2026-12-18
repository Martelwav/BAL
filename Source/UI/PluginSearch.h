#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    /** Recherche de plugin : un champ de texte filtre la liste (nom, constructeur, catégorie, format).
        Entrée ou double-clic : choisit le plugin ; Échap : ferme. Accents et casse ignorés. */
    class PluginSearchContent : public juce::Component, private juce::ListBoxModel
    {
    public:
        PluginSearchContent (const juce::Array<juce::PluginDescription>& all, std::function<void (int)> pick)
            : list (all), onPick (std::move (pick))
        {
            search.setTextToShowWhenEmpty (BAL_TR ("Tapez le nom d'un plugin, un constructeur ou une catégorie…"), col::faint);
            search.setFont (uiFont (16.0f));
            search.onTextChange = [this] { rebuild(); };
            search.onReturnKey = [this] { choose (box.getSelectedRow()); };
            search.onEscapeKey = [this] { if (auto* dw = findParentComponentOfClass<juce::DialogWindow>()) dw->closeButtonPressed(); };
            addAndMakeVisible (search);
            box.setModel (this);
            box.setRowHeight (26);
            box.setMultipleSelectionEnabled (false);
            addAndMakeVisible (box);
            setSize (560, 420);
            rebuild();
            search.grabKeyboardFocus();
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (12);
            search.setBounds (r.removeFromTop (34));
            r.removeFromTop (8);
            box.setBounds (r);
        }

        void paint (juce::Graphics& g) override { g.fillAll (juce::Colour (0xff1a2029)); }

    private:
        static juce::String fold (const juce::String& s)
        {
            auto t = s.toLowerCase();
            const char* from[] = { "é", "è", "ê", "ë", "à", "â", "ä", "î", "ï", "ô", "ö", "ù", "û", "ü", "ç", "œ" };
            const char* to[]   = { "e", "e", "e", "e", "a", "a", "a", "i", "i", "o", "o", "u", "u", "u", "c", "oe" };
            for (size_t i = 0; i < std::size (from); ++i) t = t.replace (juce::String::fromUTF8 (from[i]), to[i]);
            return t;
        }

        void rebuild()
        {
            const auto q = fold (search.getText().trim());
            rows.clear();
            for (int i = 0; i < list.size(); ++i)
            {
                const auto& d = list[i];
                const auto hay = fold (d.name + " " + d.manufacturerName + " " + d.category + " " + d.pluginFormatName);
                bool ok = true;
                for (auto& w : juce::StringArray::fromTokens (q, " ", ""))
                    if (w.isNotEmpty() && ! hay.contains (w)) { ok = false; break; }
                if (ok) rows.add (i);
            }
            box.updateContent();
            if (rows.size() > 0) box.selectRow (0);
            box.repaint();
        }

        void choose (int row)
        {
            if (! juce::isPositiveAndBelow (row, rows.size())) return;
            const int idx = rows[row];
            auto cb = onPick;
            if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
                juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<juce::DialogWindow> (dw)] { if (sp) delete sp.getComponent(); });
            if (cb) cb (idx);
        }

        int getNumRows() override { return rows.size(); }

        void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
        {
            if (! juce::isPositiveAndBelow (row, rows.size())) return;
            const auto& d = list[rows[row]];
            g.fillAll (selected ? col::panel2 : (row % 2 ? col::row : col::bg));
            g.setColour (col::text);
            g.setFont (uiFont (14.0f, true));
            g.drawText (d.name, 10, 0, w / 2, h, juce::Justification::centredLeft);
            g.setColour (col::dim);
            g.setFont (uiFont (12.5f));
            g.drawText (d.manufacturerName + "  ·  " + d.category.fromLastOccurrenceOf ("|", false, false) + "  ·  " + d.pluginFormatName,
                        w / 2, 0, w / 2 - 10, h, juce::Justification::centredRight);
        }

        void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override { choose (row); }
        void returnKeyPressed (int row) override { choose (row); }

        const juce::Array<juce::PluginDescription>& list;
        std::function<void (int)> onPick;
        juce::Array<int> rows;
        juce::TextEditor search;
        juce::ListBox box;
    };

    /** Ouvre la recherche de plugin ; onPick reçoit l'index dans `all`. */
    inline void openPluginSearch (const juce::Array<juce::PluginDescription>& all, std::function<void (int)> onPick)
    {
        // copie : la liste doit survivre à la fenêtre
        auto copy = std::make_shared<juce::Array<juce::PluginDescription>> (all);
        auto* content = new PluginSearchContent (*copy, [copy, onPick] (int i) { if (onPick) onPick (i); });
        juce::DialogWindow::LaunchOptions o;
        o.content.setOwned (content);
        o.dialogTitle = BAL_TR ("Rechercher un plugin");
        o.dialogBackgroundColour = juce::Colour (0xff1a2029);
        o.useNativeTitleBar = true;
        o.resizable = true;
        o.launchAsync();
    }
}
