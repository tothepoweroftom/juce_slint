#include "PluginProcessor.h"
#include "PluginEditor.h"

//==============================================================================
namespace
{
    // Constant-power pan: 0..1 → left/right gains using a sin/cos law.
    std::pair<float, float> panGains (float panLinear)
    {
        // panLinear: -1 (L) .. +1 (R). Map to angle [0, pi/2].
        const float angle = (panLinear * 0.5f + 0.5f) * (juce::MathConstants<float>::pi * 0.5f);
        return { std::sin (angle), std::cos (angle) };  // {left, right}
    }
}

PluginProcessor::PluginProcessor()
     : AudioProcessor (BusesProperties()
                       .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
       apvts (*this, nullptr, "PARAMS",
              {
                  std::make_unique<juce::AudioParameterFloat> (
                      juce::ParameterID { "gain", 1 },
                      "Gain",
                      juce::NormalisableRange<float> (kGainMinDb, kGainMaxDb, 0.01f),
                      kGainDefaultDb),
                  std::make_unique<juce::AudioParameterFloat> (
                      juce::ParameterID { "pan", 1 },
                      "Pan",
                      juce::NormalisableRange<float> (kPanMin, kPanMax, 0.01f),
                      kPanDefault),
                  std::make_unique<juce::AudioParameterBool> (
                      juce::ParameterID { "bypass", 1 },
                      "Bypass",
                      false)
              })
{
    gainParameter = apvts.getRawParameterValue ("gain");
    panParameter = apvts.getRawParameterValue ("pan");
    bypassParameter = apvts.getRawParameterValue ("bypass");
}

PluginProcessor::~PluginProcessor()
{
}

//==============================================================================
const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

bool PluginProcessor::acceptsMidi() const
{
   #if JucePlugin_WantsMidiInput
    return true;
   #else
    return false;
   #endif
}

bool PluginProcessor::producesMidi() const
{
   #if JucePlugin_ProducesMidiOutput
    return true;
   #else
    return false;
   #endif
}

bool PluginProcessor::isMidiEffect() const
{
   #if JucePlugin_IsMidiEffect
    return true;
   #else
    return false;
   #endif
}

double PluginProcessor::getTailLengthSeconds() const
{
    return 0.0;
}

//==============================================================================
int PluginProcessor::getNumPrograms()
{
    return juce::jmax (1, getFactoryPresets().size());
}

int PluginProcessor::getCurrentProgram()
{
    return currentProgram;
}

void PluginProcessor::setCurrentProgram (int index)
{
    const auto& presets = getFactoryPresets();
    if (index >= 0 && index < presets.size())
    {
        currentProgram = index;
        const auto& p = presets.getReference (index);
        if (auto* g = apvts.getParameter ("gain"))
            g->setValueNotifyingHost (p.gainNorm);
        if (auto* pn = apvts.getParameter ("pan"))
            pn->setValueNotifyingHost (p.panNorm);
    }
}

const juce::String PluginProcessor::getProgramName (int index)
{
    const auto& presets = getFactoryPresets();
    if (index >= 0 && index < presets.size())
        return presets.getReference (index).name;
    return {};
}

void PluginProcessor::changeProgramName (int index, const juce::String& newName)
{
    juce::ignoreUnused (index, newName);
}

//==============================================================================
const juce::Array<PluginProcessor::Preset>& PluginProcessor::getFactoryPresets()
{
    static const juce::Array<Preset> presets = [] {
        // gainNorm: 0..1 across -24..+24 dB (0.5 = 0 dB).
        // panNorm:  0..1 across -1..+1     (0.5 = centre).
        juce::Array<Preset> p;
        p.add ({ "Init",        0.5f,  0.5f });
        p.add ({ "Unity",       0.5f,  0.5f });
        p.add ({ "+6 dB Boost", 0.625f, 0.5f });
        p.add ({ "Trim -6 dB",  0.375f, 0.5f });
        p.add ({ "Hard L",      0.5f,  0.0f });
        p.add ({ "Hard R",      0.5f,  1.0f });
        p.add ({ "L30",         0.5f,  0.35f });
        p.add ({ "R30",         0.5f,  0.65f });
        return p;
    }();
    return presets;
}

float PluginProcessor::getMeterLevel (int channel) const
{
    if (channel >= 0 && channel < 2)
        return meterLevels[channel].load (std::memory_order_relaxed);
    return 0.0f;
}

//==============================================================================
void PluginProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused (sampleRate, samplesPerBlock);
    meterLevels[0].store (0.0f, std::memory_order_relaxed);
    meterLevels[1].store (0.0f, std::memory_order_relaxed);
}

void PluginProcessor::releaseResources()
{
}

bool PluginProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
     && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    if (layouts.getMainOutputChannelSet() != layouts.getMainInputChannelSet())
        return false;

    return true;
}

void PluginProcessor::processBlock (juce::AudioBuffer<float>& buffer,
                                    juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused (midiMessages);

    juce::ScopedNoDenormals noDenormals;
    auto totalNumInputChannels  = getTotalNumInputChannels();
    auto totalNumOutputChannels = getTotalNumOutputChannels();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear (i, 0, buffer.getNumSamples());

    const bool bypassed = bypassParameter->load() > 0.5f;

    if (! bypassed)
    {
        const float gainDb = gainParameter->load();
        const float gainLinear = juce::Decibels::decibelsToGain (gainDb);
        const float panLinear = panParameter->load();  // -1..+1
        auto [leftGain, rightGain] = panGains (panLinear);

        if (totalNumInputChannels == 2)
        {
            auto* left = buffer.getWritePointer (0);
            auto* right = buffer.getWritePointer (1);
            const int n = buffer.getNumSamples();

            for (int i = 0; i < n; ++i)
            {
                left[i]  *= gainLinear * leftGain;
                right[i] *= gainLinear * rightGain;
            }
        }
        else
        {
            // Mono: apply gain (pan is meaningless on mono→mono).
            for (int ch = 0; ch < totalNumInputChannels; ++ch)
            {
                auto* data = buffer.getWritePointer (ch);
                juce::FloatVectorOperations::multiply (data, gainLinear, buffer.getNumSamples());
            }
        }
    }

    // Metering — per-channel peak (post-gain, pre-decay). Decayed here so the
    // editor timer only reads. ~10 dB/s decay.
    const int n = buffer.getNumSamples();
    const float decayPerSample = std::pow (0.1f, 1.0f / std::max (1.0, getSampleRate() * 0.1));
    for (int ch = 0; ch < juce::jmin (totalNumOutputChannels, 2); ++ch)
    {
        auto* data = buffer.getReadPointer (ch);
        float blockPeak = 0.0f;
        for (int i = 0; i < n; ++i)
            blockPeak = juce::jmax (blockPeak, std::abs (data[i]));

        float prev = meterLevels[ch].load (std::memory_order_relaxed);
        // If this block is louder, jump up; otherwise decay toward 0.
        float next = juce::jmax (blockPeak, prev * decayPerSample);
        meterLevels[ch].store (next, std::memory_order_relaxed);
    }
}

//==============================================================================
bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new PluginEditor (*this);
}

//==============================================================================
void PluginProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("program", currentProgram, nullptr);
    std::unique_ptr<juce::XmlElement> xml (state.createXml());
    copyXmlToBinary (*xml, destData);
}

void PluginProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));
    if (xml != nullptr && xml->hasTagName (apvts.state.getType()))
    {
        apvts.replaceState (juce::ValueTree::fromXml (*xml));
        currentProgram = xml->getIntAttribute ("program", 0);
    }
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
