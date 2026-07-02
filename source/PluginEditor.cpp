#include "PluginEditor.h"

namespace
{
    // Format the gain parameter (normalised 0..1) as a dB string.
    juce::String gainText (float norm)
    {
        const float db = PluginProcessor::kGainMinDb
                         + norm * (PluginProcessor::kGainMaxDb - PluginProcessor::kGainMinDb);
        if (db <= PluginProcessor::kGainMinDb + 0.05f)
            return "-" + juce::String (PluginProcessor::kGainMinDb, 1) + " dB";
        return juce::String (db, 1) + " dB";
    }

    // Format the pan parameter (normalised 0..1) as L/C/R + amount.
    juce::String panText (float norm)
    {
        const float panLinear = norm * 2.0f - 1.0f;  // -1..+1
        if (std::abs (panLinear) < 0.02f)
            return "C";
        const int pct = juce::roundToInt (std::abs (panLinear) * 100.0f);
        return (panLinear < 0.0f ? "L" : "R") + juce::String (pct);
    }
}

PluginEditor::PluginEditor (PluginProcessor& p)
    : AudioProcessorEditor (&p), processorRef (p)
{
    addAndMakeVisible (view);

    // --- Populate the preset list ------------------------------------------------
    const auto& presets = processorRef.getFactoryPresets();
    presetModel = std::make_shared<slint::VectorModel<slint::SharedString>>();
    for (const auto& pr : presets)
        presetModel->push_back (slint::SharedString (pr.name));
    view.ui->set_presets (presetModel);

    // --- Slint → JUCE callbacks --------------------------------------------------
    view.ui->on_gain_changed ([this] (float norm)
    {
        if (auto* param = processorRef.apvts.getParameter ("gain"))
            param->setValueNotifyingHost (norm);
    });

    view.ui->on_pan_changed ([this] (float norm)
    {
        if (auto* param = processorRef.apvts.getParameter ("pan"))
            param->setValueNotifyingHost (norm);
    });

    view.ui->on_bypass_toggled ([this]
    {
        if (auto* param = processorRef.apvts.getParameter ("bypass"))
            param->setValueNotifyingHost (param->getValue() < 0.5f ? 1.0f : 0.0f);
    });

    view.ui->on_preset_selected ([this] (int index)
    {
        processorRef.setCurrentProgram (index);
    });

    // Initialise the UI from the current parameter state.
    pullStateToSlint();

    // Poll at ~30 Hz for parameter automation, metering, and display strings.
    startTimerHz (30);

    setSize (496, 324);
}

PluginEditor::~PluginEditor()
{
    stopTimer();
}

void PluginEditor::paint (juce::Graphics& g)
{
    juce::ignoreUnused (g);
    // The Slint view is opaque and fills the whole editor.
}

void PluginEditor::resized()
{
    view.setBounds (getLocalBounds());
}

void PluginEditor::timerCallback()
{
    pullStateToSlint();
}

void PluginEditor::pullStateToSlint()
{
    // Gain + display string.
    if (auto* gp = processorRef.apvts.getParameter ("gain"))
    {
        const float v = gp->getValue();
        if (std::abs (v - lastGain) > 1.0e-4f)
        {
            lastGain = v;
            view.ui->set_gain (v);
            view.ui->set_gain_text (slint::SharedString (gainText (v).toRawUTF8()));
        }
    }

    // Pan + display string.
    if (auto* pp = processorRef.apvts.getParameter ("pan"))
    {
        const float v = pp->getValue();
        if (std::abs (v - lastPan) > 1.0e-4f)
        {
            lastPan = v;
            view.ui->set_pan (v);
            view.ui->set_pan_text (slint::SharedString (panText (v).toRawUTF8()));
        }
    }

    // Bypass.
    if (auto* bp = processorRef.apvts.getParameter ("bypass"))
    {
        const bool bypassed = bp->getValue() > 0.5f;
        if (bypassed != lastBypass)
        {
            lastBypass = bypassed;
            view.ui->set_bypassed (bypassed);
        }
    }

    // Program / preset.
    const int prog = processorRef.getCurrentProgram();
    if (prog != lastProgram)
    {
        lastProgram = prog;
        view.ui->set_current_preset (prog);
    }

    // Metering (0..1, already decayed in the processor).
    view.ui->set_meter_left  (processorRef.getMeterLevel (0));
    view.ui->set_meter_right (processorRef.getMeterLevel (1));
}
