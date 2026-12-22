#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    /** Mode LIVE (cadenas) : tout reste jouable (GO, pads, snapshots, MIDI/OSC, mutes, bypass, volumes
        des racks) mais l'édition est verrouillée. Une tentative affiche un message bref, sans rien bloquer. */
    inline std::atomic<bool> liveLocked { false };

    /** Petit message flottant près de l'endroit du clic. */
    class LockToast : public juce::Component, private juce::Timer
    {
    public:
        static void show (juce::Component* near, const juce::String& text = {})
        {
            auto* top = near != nullptr ? near->getTopLevelComponent() : nullptr;
            if (top == nullptr) return;
            static juce::Component::SafePointer<LockToast> current;
            if (current != nullptr) delete current.getComponent();
            auto* t = new LockToast (text.isNotEmpty() ? text : BAL_TR ("Mode LIVE : édition verrouillée — déverrouillez avec le cadenas"));
            current = t;
            top->addAndMakeVisible (t);
            auto p = top->getLocalPoint (nullptr, juce::Desktop::getMousePosition());
            const int w = 470, h = 40;
            t->setBounds (juce::Rectangle<int> (p.x - w / 2, p.y - h - 14, w, h).constrainedWithin (top->getLocalBounds().reduced (6)));
            t->toFront (false);
        }

    private:
        explicit LockToast (juce::String t) : text (std::move (t)) { setInterceptsMouseClicks (false, false); startTimer (1800); }
        juce::String text;
        void timerCallback() override { stopTimer(); juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<LockToast> (this)] { if (sp) delete sp.getComponent(); }); }
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (1.0f);
            g.setColour (juce::Colours::black.withAlpha (0.35f));
            g.fillRoundedRectangle (r.translated (0, 2), 8.0f);
            g.setColour (juce::Colour (0xff2a0f0f));
            g.fillRoundedRectangle (r, 8.0f);
            g.setColour (juce::Colour (0xffe2433f));
            g.drawRoundedRectangle (r, 8.0f, 1.6f);
            g.setColour (juce::Colours::white);
            g.setFont (uiFont (14.5f, true));
            g.drawFittedText (text, getLocalBounds().reduced (12, 0),
                              juce::Justification::centred, 1);
        }
    };

    /** Retourne true (et affiche le message) si l'action est interdite en mode LIVE. */
    inline bool blockedByLiveLock (juce::Component* near)
    {
        if (! liveLocked.load()) return false;
        LockToast::show (near);
        return true;
    }

    /** Bouclier transparent posé sur une zone : en mode LIVE il intercepte les clics, sauf sur les
        commandes autorisées (liste), et affiche le message. Hors LIVE il est invisible. */
    class LockShield : public juce::Component, private juce::Timer
    {
    public:
        explicit LockShield (juce::Component& parentToCover) : parent (parentToCover)
        {
            parent.addChildComponent (this);
            setAlwaysOnTop (true);
            startTimerHz (6);
            timerCallback();
        }
        void allow (juce::Component* c) { allowed.add (c); }
        void allowWhere (std::function<bool (juce::Point<int>)> f) { allowFn = std::move (f); }

        bool hitTest (int x, int y) override
        {
            for (auto& c : allowed)
                if (c != nullptr && c->isShowing() && getLocalArea (c, c->getLocalBounds()).contains (x, y))
                    return false;
            if (allowFn && allowFn (localPointToGlobal (juce::Point<int> (x, y)))) return false;
            return true;
        }
        void mouseDown (const juce::MouseEvent&) override { LockToast::show (this); }
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override {}
        void paint (juce::Graphics& g) override
        {
            // léger voile hachuré : on voit que la zone est verrouillée
            g.setColour (col::red.withAlpha (0.035f));
            for (int x = -getHeight(); x < getWidth(); x += 18)
                g.drawLine ((float) x, (float) getHeight(), (float) (x + getHeight()), 0.0f, 1.0f);
        }

    private:
        void timerCallback() override
        {
            const bool on = liveLocked.load();
            if (on != isVisible()) setVisible (on);
            if (on && getBounds() != parent.getLocalBounds()) setBounds (parent.getLocalBounds());
        }
        juce::Component& parent;
        juce::Array<juce::Component::SafePointer<juce::Component>> allowed;
        std::function<bool (juce::Point<int>)> allowFn;
    };

    /** Bouton cadenas de la barre du haut : clic pour verrouiller, appui long (1 s) pour déverrouiller. */
    class LockButton : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
    {
    public:
        std::function<void (bool)> onChange;
        /** Clic sur le cadenas verrouillé : renvoie true si un mot de passe est posé (et demandé ici), false pour garder le maintien 1 s. */
        std::function<bool()> onUnlockRequest;
        LockButton()
        {
            setTooltip (BAL_TR ("Mode LIVE : clic pour verrouiller l'édition. Maintenir 1 seconde pour déverrouiller."));
            startTimerHz (20);
        }
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (1.0f);
            const bool on = liveLocked.load();
            g.setColour (on ? col::red : col::panel2);
            g.fillRoundedRectangle (r, 6.0f);
            g.setColour (on ? col::red.brighter (0.4f) : col::line);
            g.drawRoundedRectangle (r, 6.0f, on ? 2.0f : 1.0f);
            if (holdProgress > 0.0f)
            {
                g.setColour (juce::Colours::white.withAlpha (0.35f));
                g.fillRoundedRectangle (r.withWidth (r.getWidth() * holdProgress), 6.0f);
            }
            // cadenas dessiné
            auto ic = r.removeFromLeft (r.getHeight()).reduced (r.getHeight() * 0.2f);
            const auto ink = on ? juce::Colours::white : col::text;
            g.setColour (ink);
            auto body = ic.withTrimmedTop (ic.getHeight() * 0.45f);
            g.fillRoundedRectangle (body, 2.0f);
            juce::Path shackle;
            const float sw = body.getWidth() * 0.62f, sx = body.getCentreX() - sw / 2;
            shackle.startNewSubPath (sx, body.getY());
            shackle.lineTo (sx, ic.getY() + sw * 0.5f);
            shackle.addArc (sx, ic.getY(), sw, sw, -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi, false);
            if (on) shackle.lineTo (sx + sw, body.getY());
            else    shackle.lineTo (sx + sw, ic.getY() + sw * 0.75f);
            g.strokePath (shackle, juce::PathStrokeType (2.2f));
            g.setColour (on ? col::red : col::panel2);
            g.fillEllipse (juce::Rectangle<float> (3.5f, 3.5f).withCentre (body.getCentre()));
            g.setColour (ink);
            g.setFont (titleFont (juce::jmin (20.0f, r.getHeight() * 0.5f)));
            g.drawFittedText (on ? juce::String ("LIVE") : juce::String ("EDIT"), r.toNearestInt().withTrimmedRight (4), juce::Justification::centred, 1);
        }
        void mouseDown (const juce::MouseEvent&) override
        {
            if (! liveLocked.load()) { set (true); return; }
            if (onUnlockRequest && onUnlockRequest()) return;
            pressStart = juce::Time::getMillisecondCounterHiRes();
        }
        void mouseUp (const juce::MouseEvent&) override
        {
            if (pressStart > 0.0 && liveLocked.load())
                LockToast::show (this, BAL_TR ("Maintenez le cadenas 1 seconde pour déverrouiller"));   // relâché trop tôt
            pressStart = 0.0; holdProgress = 0.0f; repaint();
        }
        void set (bool on) { liveLocked.store (on); repaint(); if (onChange) onChange (on); }

    private:
        void timerCallback() override
        {
            if (pressStart > 0.0)
            {
                holdProgress = (float) juce::jlimit (0.0, 1.0, (juce::Time::getMillisecondCounterHiRes() - pressStart) / 1000.0);
                if (holdProgress >= 1.0f) { pressStart = 0.0; holdProgress = 0.0f; set (false); }
                repaint();
            }
            if (lastState != liveLocked.load()) { lastState = liveLocked.load(); repaint(); }
        }
        double pressStart = 0.0;
        float holdProgress = 0.0f;
        bool lastState = false;
    };
}
