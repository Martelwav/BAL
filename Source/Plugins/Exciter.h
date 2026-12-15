#pragma once

#include "BalProcessor.h"

namespace bal
{
    /** BAL Exciter — génération d'harmoniques sur la bande haute (paires/impaires dosables),
        traitée en sur-échantillonnage x2 IIR (latence de quelques échantillons, déclarée à l'hôte). */
    class Exciter : public BalProcessor
    {
    public:
        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout l;
            auto g = makeGroup ("main", "Exciter");
            g->addChild (makeFloat ("freq", "Frequency", 800.0f, 12000.0f, 3500.0f, 3000.0f, "Hz"));
            g->addChild (makeFloat ("drive", "Drive", 0.0f, 24.0f, 8.0f, 0.0f, "dB", 0.1f));
            g->addChild (makeFloat ("amount", "Amount", 0.0f, 100.0f, 30.0f, 0.0f, "%"));
            g->addChild (makeFloat ("color", "Even / Odd", 0.0f, 100.0f, 50.0f, 0.0f, "%"));
            g->addChild (makeFloat ("output", "Output", -12.0f, 12.0f, 0.0f, 0.0f, "dB", 0.1f));
            g->addChild (makeBool  ("listen", "Harmonics Only", false));
            l.add (std::move (g));
            return l;
        }

        Exciter() : BalProcessor ("BAL Exciter", createLayout())
        {
            pFreq = raw ("freq"); pDrive = raw ("drive"); pAmount = raw ("amount");
            pColor = raw ("color"); pOut = raw ("output"); pListen = raw ("listen");
        }

        void prepare (double sr, int block) override
        {
            oversampler = std::make_unique<juce::dsp::Oversampling<float>> (2, 1,
                              juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, false, true);
            oversampler->initProcessing ((size_t) block);
            setLatencySamples ((int) oversampler->getLatencyInSamples());
            for (auto& f : hp1) f.reset();
            for (auto& f : hp2) f.reset();
            lastF = -1;
            juce::ignoreUnused (sr);
        }

        void process (juce::AudioBuffer<float>& buf, int nCh, int n) override
        {
            if (oversampler == nullptr) return;
            const double osr = sampleRate * 2.0;
            const float f = v (pFreq);
            if (f != lastF)
            {
                const auto c = dsp::makeCoeffs (dsp::FilterType::lowCut, osr, f, 0.707, 0);
                for (auto& h : hp1) h.c = c;
                for (auto& h : hp2) h.c = c;
                lastF = f;
            }
            const float drive = dbToGain (v (pDrive)), amount = v (pAmount) * 0.01f;
            const float even = v (pColor) * 0.01f, outG = dbToGain (v (pOut));
            const bool listen = vb (pListen);
            constexpr float bias = 0.35f;
            const float biasOff = std::tanh (bias);

            juce::dsp::AudioBlock<float> block (buf.getArrayOfWritePointers(), (size_t) nCh, (size_t) n);
            auto up = oversampler->processSamplesUp (block);
            for (size_t c = 0; c < up.getNumChannels(); ++c)
            {
                auto* d = up.getChannelPointer (c);
                for (size_t i = 0; i < up.getNumSamples(); ++i)
                {
                    const float x = d[i];
                    const float hi = hp1[c].process (x) * drive;
                    const float odd = std::tanh (hi);
                    const float ev = std::tanh (hi + bias) - biasOff;
                    const float sat = (odd * (1.0f - even) + ev * even) / juce::jmax (1.0f, drive * 0.5f);
                    const float harm = hp2[c].process (sat); // retire le DC / l'intermodulation grave
                    d[i] = (listen ? harm : x + harm * amount) * outG;
                }
            }
            oversampler->processSamplesDown (block);
        }

    private:
        std::atomic<float> *pFreq, *pDrive, *pAmount, *pColor, *pOut, *pListen;
        std::unique_ptr<juce::dsp::Oversampling<float>> oversampler;
        std::array<dsp::Biquad, 2> hp1, hp2;
        float lastF = -1;
    };
}
