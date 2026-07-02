#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include <atomic>

#if (MSVC)
#include "ipps.h"
#endif

class PluginProcessor : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // Public so the editor can attach to / read from it.
    juce::AudioProcessorValueTreeState apvts;

    // Parameter ranges.
    static constexpr float kGainMinDb = -24.0f;
    static constexpr float kGainMaxDb = 24.0f;
    static constexpr float kGainDefaultDb = 0.0f;
    static constexpr float kPanMin = -1.0f;   // full left
    static constexpr float kPanMax = 1.0f;    // full right
    static constexpr float kPanDefault = 0.0f; // centre

    // Metering (0..1, peak-held with decay applied in processBlock).
    float getMeterLevel (int channel) const;  // 0 = L, 1 = R

    // Factory presets — name + normalised gain/pan (0..1).
    struct Preset
    {
        const char* name;
        float gainNorm;   // 0..1, maps to kGainMinDb..kGainMaxDb
        float panNorm;    // 0..1, maps to kPanMin..kPanMax
    };
    static const juce::Array<Preset>& getFactoryPresets();

private:
    std::atomic<float>* gainParameter = nullptr;
    std::atomic<float>* panParameter = nullptr;
    std::atomic<float>* bypassParameter = nullptr;

    // Meter state — per-channel peak with exponential decay.
    std::atomic<float> meterLevels[2] { { 0.0f }, { 0.0f } };

    int currentProgram = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginProcessor)
};
