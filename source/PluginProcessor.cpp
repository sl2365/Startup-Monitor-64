#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <algorithm>
#include <cstdint>
#include <cmath>

#if JUCE_WINDOWS
 #include <windows.h>
#endif

namespace
{
juce::File resolveDataDirectory(const juce::File& parentDirectory)
{
    const auto dataDirectory = parentDirectory.getChildFile("Afterglow_Data");
    const auto legacyDirectory = parentDirectory.getChildFile("Afterglow");
    if (legacyDirectory.isDirectory())
        legacyDirectory.moveFileTo(dataDirectory);

    return dataDirectory;
}

constexpr std::array<const char*, 3> sequencerColourIds
{
    "sequencerHue", "sequencerSaturation", "sequencerLuminance"
};
constexpr auto waveformMidiLearnId = "sequencerWaveformAction";
constexpr auto userWaveformMidiLearnId = "sequencerUserWaveformAction";
constexpr auto sequencerStepNudgeMidiLearnId = "sequencerStepNudge";
constexpr auto sequencerGateNudgeMidiLearnId = "sequencerGateNudge";

// One absolute CC position increment equals one sequencer cell. The signed
// difference also preserves the exact net movement when audio-thread MIDI
// updates are coalesced before the message-thread handler runs.
constexpr int absoluteNudgeDelta(int previous, int current) noexcept
{
    return current - previous;
}

constexpr int nudgeSourceIndex(int index, int displacement,
                               int count) noexcept
{
    return count > 0
        ? (index - displacement % count + count) % count : 0;
}

void setParameterActualValue(
    juce::AudioProcessorValueTreeState& parameters,
    const juce::String& parameterId, float value)
{
    auto* parameter = parameters.getParameter(parameterId);
    if (parameter == nullptr || ! std::isfinite(value))
        return;

    const auto& range = parameter->getNormalisableRange();
    const float legal = range.snapToLegalValue(
        juce::jlimit(range.start, range.end, value));
    const float normalised = parameter->convertTo0to1(legal);
    if (juce::approximatelyEqual(parameter->getValue(), normalised))
        return;

    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost(normalised);
    parameter->endChangeGesture();
}

// Keep Freeze Time's rotary travel and its inverse identical to Expanse.
// The finite slope at INF avoids a large angular jump to the first 0.1 s.
juce::NormalisableRange<float> freezeTimeTravelRange()
{
    constexpr float scale = 1.5f;
    constexpr float step = 0.1f;
    auto range = juce::NormalisableRange<float>(0.0f,
        afterglow::freeze::freezeTimeMax,
        [scale](float start, float end, float position)
        {
            if (position <= 0.0f) return start;
            if (position >= 1.0f) return end;
            return start + scale * std::expm1(
                position * std::log1p((end - start) / scale));
        },
        [scale](float start, float end, float value)
        {
            if (value <= start) return 0.0f;
            if (value >= end) return 1.0f;
            return std::log1p((value - start) / scale)
                / std::log1p((end - start) / scale);
        },
        [step](float start, float end, float value)
        {
            return juce::jlimit(start, end, start
                + std::round((value - start) / step) * step);
        });
    range.interval = step;
    return range;
}

namespace ParameterIds
{
constexpr auto timeL = "timeL";
constexpr auto timeR = "timeR";
constexpr auto echoOffset = "echoOffset";
constexpr auto link = "link";
constexpr auto syncL = "syncL";
constexpr auto syncR = "syncR";
constexpr auto pingPong = "pingPong";
constexpr auto delayStyle = "delayStyle";
constexpr auto divisionL = "divisionL";
constexpr auto divisionR = "divisionR";
constexpr auto multiTap = "multiTap";
constexpr auto multiTapSync = "multiTapSync";
constexpr std::array<const char*, 4> tapTime
{
    "tap1Time", "tap2Time", "tap3Time", "tap4Time"
};
constexpr std::array<const char*, 4> tapDivision
{
    "tap1Division", "tap2Division", "tap3Division", "tap4Division"
};
constexpr std::array<const char*, 4> tapPan
{
    "tap1Pan", "tap2Pan", "tap3Pan", "tap4Pan"
};
constexpr std::array<const char*, 4> tapLevel
{
    "tap1Level", "tap2Level", "tap3Level", "tap4Level"
};
constexpr std::array<const char*, 4> tapEnabled
{
    "tap1Enabled", "tap2Enabled", "tap3Enabled", "tap4Enabled"
};
constexpr auto feedback = "feedback";
constexpr auto cross = "cross";
constexpr auto spread = "spread";
constexpr auto duck = "duck";
constexpr auto duckAttack = "duckAttack";
constexpr auto duckRelease = "duckRelease";
constexpr auto diffusionAmount = "diffusionAmount";
constexpr auto diffusionSize = "diffusionSize";
constexpr auto modulationAmount = "modulationAmount";
constexpr auto modulationRate = "modulationRate";
constexpr auto pitchShift = "pitchShift";
constexpr auto pitchDetune = "pitchDetune";
constexpr auto ghostShift = "ghostShift";
constexpr auto ghostDetune = "ghostDetune";
constexpr auto phaserResonance = "phaserResonance";
constexpr auto phaserStages = "phaserStages";
constexpr auto pitchMix = "pitchMix";
constexpr auto mix = "mix";
constexpr auto lowCut = "lowCut";
constexpr auto highCut = "highCut";
constexpr auto output = "output";
constexpr auto bypass = "bypass";
constexpr auto freeze = "freeze";
constexpr auto freezeToggle = "freezeToggle";
constexpr auto freezeBuffer = "freezeBuffer";
constexpr auto freezeTime = "freezeTime";
constexpr auto freezeSync = "freezeSync";
constexpr auto mode = "mode";
constexpr auto distortionType = "distortionType";
constexpr auto drive = "drive";
constexpr auto age = "age";
constexpr auto wow = "wow";
constexpr auto flutter = "flutter";
constexpr auto twinTapeSpeed1 = "twinTapeSpeed1";
constexpr auto twinTapeSpeed2 = "twinTapeSpeed2";
constexpr auto twinTapeAge1 = "twinTapeAge1";
constexpr auto twinTapeShine1 = "twinTapeShine1";
constexpr auto twinTapeAge2 = "twinTapeAge2";
constexpr auto twinTapeShine2 = "twinTapeShine2";
constexpr auto twinTapeGain1 = "twinTapeGain1";
constexpr auto twinTapeGain2 = "twinTapeGain2";
}

namespace ModeIndex
{
constexpr int digital = 0;
constexpr int tape = 1;
constexpr int bbd = 2;
constexpr int hifi = 3;
constexpr int ghost = 4;
constexpr int pitch = 5;
constexpr int reversePitch = 6;
constexpr int lofi = 7;
constexpr int crystal = 8;
constexpr int phaser = 9;
constexpr int lushPitch = 10;
constexpr int chromeTape = 11;
constexpr int analogue = 12;
constexpr int chaos = 13;
constexpr int pureReverse = 14;
constexpr int reverseChaos = 15;
constexpr int reverseForward = 16;
constexpr int tapeII = 17;
constexpr int colour = 18;
constexpr int twinTape = 19;
constexpr int grain = 20;
}

namespace DelayStyleIndex
{
constexpr int single = 0;
constexpr int dual = 1;
constexpr int ratio = 2;
constexpr int pingPong = 3;
constexpr int quad = 4;
}

constexpr float smoothingSeconds = 0.020f;
constexpr float tapeTimeSmoothingSeconds = 0.080f;
constexpr float maximumModulationDelaySeconds = 0.035f;
constexpr float minimumModulationRangeSeconds = 0.0025f;
constexpr float modulationRangePerDelaySecond = 0.13f;
constexpr float maximumDriveGain = 16.0f;
constexpr float defaultPitchShiftSemitones = 7.0f;
constexpr float maximumPitchShiftSemitones = 24.0f;
constexpr float maximumPitchDetuneSemitones = 1.0f;
constexpr float maximumGhostShiftHz = 1000.0f;
constexpr float maximumGhostDetuneHz = 100.0f;
constexpr float defaultGhostShiftHz = 0.0f;
constexpr float defaultGhostDetuneHz = 14.0f;
constexpr float pitchWindowSeconds = 0.080f;
constexpr float minimumDiffusionSizeFraction = 0.02f;
constexpr float maximumDiffusionModulationSeconds = 0.008f;
constexpr std::array<std::array<float, 4>, 2> diffusionStageFractions
{{
    { 0.109f, 0.193f, 0.301f, 0.397f },
    { 0.131f, 0.211f, 0.277f, 0.381f }
}};
const juce::StringArray tempoDivisionNames
{
    "1/128", "1/64 T", "1/64", "1/32 T", "1/64 D", "1/32", "1/16 T", "1/32 D",
    "1/16", "1/8 T", "1/16 D", "1/8", "1/4 T", "1/8 D", "1/4", "1/4 D",
    "1/2", "1/1", "2/1", "3/1", "4/1"
};
constexpr std::array<float, 21> tempoDivisionBeats
{
    0.03125f, 1.0f / 24.0f, 0.0625f, 1.0f / 12.0f, 0.09375f, 0.125f,
    1.0f / 6.0f, 0.1875f, 0.25f, 1.0f / 3.0f, 0.375f,
    0.5f, 2.0f / 3.0f, 0.75f, 1.0f, 1.5f, 2.0f, 4.0f,
    8.0f, 12.0f, 16.0f
};
constexpr int defaultLeftDivision = 14;
constexpr int defaultRightDivision = 11;
constexpr std::array<float, 4> defaultTapTimesMs
{
    250.0f, 375.0f, 500.0f, 750.0f
};
constexpr std::array<int, 4> defaultTapDivisions
{
    11, 13, 14, 15
};
constexpr std::array<float, 4> defaultTapPans
{
    -75.0f, -25.0f, 25.0f, 75.0f
};
constexpr std::array<float, 4> defaultTapLevels
{
    100.0f, 85.0f, 70.0f, 55.0f
};

float pitchRatioForSemitones(float semitones) noexcept
{
    return std::pow(2.0f, semitones / 12.0f);
}

float modulationPhaseOffsetTurns(int delayStyle, int channel) noexcept
{
    if (channel == 0)
        return 0.0f;

    switch (delayStyle)
    {
        case DelayStyleIndex::single:
            return 0.0f;
        case DelayStyleIndex::dual:
            return 0.25f;
        case DelayStyleIndex::ratio:
        case DelayStyleIndex::pingPong:
        case DelayStyleIndex::quad:
            return 0.5f;
        default:
            return 0.25f;
    }
}

float modulationDepthForDelay(float requestedDepthSamples,
                              float delaySamples,
                              float sampleRate) noexcept
{
    const float safeSampleRate = juce::jmax(1.0f, sampleRate);
    const float delaySeconds = juce::jmax(0.0f, delaySamples)
                             / safeSampleRate;
    const float availableRangeSeconds = juce::jmin(
        maximumModulationDelaySeconds,
        minimumModulationRangeSeconds
            + delaySeconds * modulationRangePerDelaySecond);
    return requestedDepthSamples
         * (availableRangeSeconds / maximumModulationDelaySeconds);
}

float floatingConverterLevels(float age) noexcept
{
    const float safeAge = juce::jlimit(0.0f, 1.0f, age);
    // 24 bits when new, 12 bits at 50% Age and 6 bits at 100%.
    const float bitDepth = 24.0f - 30.0f * safeAge
                         + 12.0f * safeAge * safeAge;
    return juce::jmax(31.0f, std::exp2(bitDepth - 1.0f) - 1.0f);
}

float quantiseFloatingConverter(float sample, float levels) noexcept
{
    return std::round(sample * levels) / levels;
}

juce::NormalisableRange<float> makeGhostShiftRange()
{
    return {
        -maximumGhostShiftHz, maximumGhostShiftHz,
        [] (float, float, float proportion)
        {
            const float bipolar = juce::jlimit(0.0f, 1.0f, proportion) * 2.0f
                                 - 1.0f;
            return std::copysign(maximumGhostShiftHz
                                     * std::pow(std::abs(bipolar), 3.0f),
                                 bipolar);
        },
        [] (float, float, float value)
        {
            const float normalised = std::cbrt(
                juce::jlimit(0.0f, 1.0f,
                             std::abs(value) / maximumGhostShiftHz));
            return 0.5f + 0.5f * std::copysign(normalised, value);
        },
        [] (float, float, float value)
        {
            return juce::jlimit(-maximumGhostShiftHz, maximumGhostShiftHz,
                                std::round(value * 10.0f) * 0.1f);
        }
    };
}

float feedbackGainForPercentage(float percentage) noexcept
{
    const float control = juce::jlimit(0.0f, 2.0f, percentage * 0.01f);
    if (control <= 0.0f)
        return 0.0f;

    if (control < 1.0f)
    {
        float calibratedGain = control;
        if (control > 0.80f)
        {
            // Retain the established near-unity calibration, including its
            // conservative replacement for the old multi-minute 95% tail.
            const float position = juce::jlimit(
                0.0f, 1.0f, (control - 0.80f) / 0.17f);
            const float blend = position * position
                              * (3.0f - 2.0f * position);
            const float doubledDecayGain = std::sqrt(control);
            calibratedGain += (doubledDecayGain - control) * blend;
        }

        // A loop's time to decay is inversely proportional to log(gain).
        // Raising the complete sub-unity calibration to 0.9 therefore adds
        // a predictable 1 / 0.9 (about 11%) to its decay duration at every
        // Feedback setting, rather than applying a mode- or preset-specific
        // gain offset.  Zero and exact unity remain exact endpoints.
        return std::pow(calibratedGain, 0.90f);
    }

    // Above 100%, retain a genuinely regenerative range.  The per-mode
    // nonlinearities stabilise the loop while the output safety stage keeps
    // the audible return bounded without flattening the feedback behaviour.
    return 1.0f + (control - 1.0f) * 0.25f;
}

float diffusionCoefficientForAmount(float amount) noexcept
{
    const float clamped = juce::jlimit(0.0f, 1.0f, amount);
    return clamped <= 0.91f
        ? clamped
        : 0.91f + (clamped - 0.91f) * (0.06f / 0.09f);
}

float phaserFeedbackLoopNormalisation(float resonance) noexcept
{
    // The all-pass chain itself has unit magnitude, but its internal
    // resonance loop can peak at 1 / (1 - r).  Phaser's audible voice is an
    // equal dry/phased mixture, so feeding that unnormalised peak into the
    // main delay loop can make a nominally sub-unity FDBK setting grow.  This
    // fixed gain removes only that resonance-dependent excess from the outer
    // loop.  It has no detector or time constants, cannot pump, and leaves
    // the audible first echo and internal Phaser resonance untouched.
    const float internalFeedback = 0.82f
        * juce::jlimit(0.0f, 1.0f, resonance);
    const float resonantPeak = 1.0f
        / juce::jmax(0.001f, 1.0f - internalFeedback);
    const float mixedPeak = 0.5f * (1.0f + resonantPeak);
    return 1.0f / juce::jmax(1.0f, mixedPeak);
}

float noiseExcitationGain(float signal, float feedback,
                          float sensitivity = 8.0f) noexcept
{
    // Compander/tape noise should follow programme material below unity.  A
    // permanent noise floor in a very short high-feedback loop becomes an
    // audible oscillator even when the user has supplied no input.  Restore
    // a small free-running component only in the intentional regenerative
    // range, fading it in smoothly between 100% and 125% loop gain.
    const float signalActivity = juce::jlimit(
        0.0f, 1.0f, std::abs(signal) * sensitivity);
    const float regenerativePosition = juce::jlimit(
        0.0f, 1.0f, (feedback - 1.0f) * 4.0f);
    const float regenerativeNoise = regenerativePosition
        * regenerativePosition * (3.0f - 2.0f * regenerativePosition);
    return juce::jlimit(0.0f, 1.0f,
                        signalActivity + regenerativeNoise * 0.25f);
}

float applyRegenerativeFeedbackColour(float sample, float feedback) noexcept
{
    // Keep every setting through exact unity byte-for-byte unchanged.  Above
    // 100%, progressively add one shared unity-slope saturation after the
    // mode-specific feedback colour.  Its unity small-signal slope preserves
    // the ability to self-oscillate, while the lower large-signal headroom
    // turns a clean limit cycle into a denser harmonic shape and prevents one
    // mode's generous internal headroom from dominating the regenerative
    // range. Freeze holds the wet output independently of this feedback path.
    const float position = juce::jlimit(
        0.0f, 1.0f, (feedback - 1.0f) * 4.0f);
    const float smoothPosition = position * position
                               * (3.0f - 2.0f * position);
    const float blend = smoothPosition;
    if (blend <= 0.0f)
        return sample;

    constexpr float headroom = 1.0f;
    const float warmed = headroom * std::tanh(sample / headroom);
    return sample + blend * (warmed - sample);
}
}

AfterglowAudioProcessor::AfterglowAudioProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "AfterglowParameters", createParameterLayout())
{
    for (auto& mapping : midiCcParameterIndices)
        mapping.store(-1, std::memory_order_relaxed);
    for (auto& value : pendingMidiCcValues)
        value.store(-1, std::memory_order_relaxed);
    for (auto& value : pendingMidiNudgeValues)
        value.store(-1, std::memory_order_relaxed);
    for (auto& value : midiNudgeFirstValues)
        value.store(-1, std::memory_order_relaxed);
    midiNudgeLastValues.fill(-1);
    bindParameterPointers();
    for (auto& value : sequencerAnimatedNormalised)
        value.store(-1.0f, std::memory_order_relaxed);
    parameters.state.setProperty("schemaVersion", stateSchemaVersion, nullptr);
    setSavedParameterState(parameters.copyState());
    getSettingsDirectory().createDirectory();
    themeSettings = getSettingsDirectory();
    if (themeSettings.createDirectory().failed()
        || ! themeSettings.hasWriteAccess())
        themeSettings = juce::File::getSpecialLocation(
            juce::File::userApplicationDataDirectory)
            .getChildFile("Dead Channel Audio")
            .getChildFile(juce::String(JucePlugin_Name) + "_Data")
            .getChildFile("Settings");
    themeSettings.createDirectory();
    afterglowTheme::readTheme(
        themeSettings.getChildFile("Theme.xml"), componentColours);
    getPresetsDirectory().createDirectory();
    getSequencesDirectory().createDirectory();
    loadDefaultInterfacePreferences();
    refreshUserSequences();
    loadMidiMappings();
}

AfterglowAudioProcessor::~AfterglowAudioProcessor()
{
    cancelPendingUpdate();
    saveMidiMappingsIfNeeded();
}

int AfterglowAudioProcessor::findParameterIndex(
    const juce::String& parameterId) const noexcept
{
    const auto* requested = parameters.getParameter(parameterId);
    if (requested == nullptr)
        return -1;

    const auto& processorParameters = getParameters();
    for (int index = 0; index < processorParameters.size(); ++index)
        if (processorParameters[index] == requested)
            return index;
    return -1;
}

int AfterglowAudioProcessor::midiTargetIndexForId(
    const juce::String& targetId) const noexcept
{
    if (targetId == sequencerColourIds[0]
        || targetId == sequencerColourIds[1]
        || targetId == sequencerColourIds[2])
        return unmappedMidiTarget;
    if (targetId == waveformMidiLearnId)
        return waveformMidiTarget;
    if (targetId == userWaveformMidiLearnId)
        return userWaveformMidiTarget;
    if (targetId == sequencerStepNudgeMidiLearnId)
        return sequencerStepNudgeMidiTarget;
    if (targetId == sequencerGateNudgeMidiLearnId)
        return sequencerGateNudgeMidiTarget;
    return findParameterIndex(targetId);
}

juce::String AfterglowAudioProcessor::midiTargetIdForIndex(
    int targetIndex) const
{
    if (targetIndex == waveformMidiTarget)
        return waveformMidiLearnId;
    if (targetIndex == userWaveformMidiTarget)
        return userWaveformMidiLearnId;
    if (targetIndex == sequencerStepNudgeMidiTarget)
        return sequencerStepNudgeMidiLearnId;
    if (targetIndex == sequencerGateNudgeMidiTarget)
        return sequencerGateNudgeMidiLearnId;

    const auto& processorParameters = getParameters();
    if (! juce::isPositiveAndBelow(targetIndex,
                                   processorParameters.size()))
        return {};
    if (const auto* parameter = dynamic_cast<
            const juce::AudioProcessorParameterWithID*>(
                processorParameters[targetIndex]))
        return parameter->getParameterID();
    return {};
}

bool AfterglowAudioProcessor::beginMidiLearn(
    const juce::String& parameterId) noexcept
{
    const int index = midiTargetIndexForId(parameterId);
    midiLearnTargetParameterIndex.store(index, std::memory_order_release);
    return index != unmappedMidiTarget;
}

void AfterglowAudioProcessor::cancelMidiLearn() noexcept
{
    midiLearnTargetParameterIndex.store(-1, std::memory_order_release);
}

bool AfterglowAudioProcessor::isMidiLearnPending(
    const juce::String& parameterId) const noexcept
{
    const int target = midiTargetIndexForId(parameterId);
    return target != unmappedMidiTarget
        && midiLearnTargetParameterIndex.load(std::memory_order_acquire)
            == target;
}

bool AfterglowAudioProcessor::assignMidiCcToParameter(
    const juce::String& parameterId, int cc, int value) noexcept
{
    const int parameterIndex = midiTargetIndexForId(parameterId);
    if (parameterIndex == unmappedMidiTarget || cc < 0 || cc >= 128)
        return false;

    for (size_t index = 0; index < midiCcParameterIndices.size(); ++index)
    {
        auto& mapping = midiCcParameterIndices[index];
        int expected = parameterIndex;
        if (mapping.compare_exchange_strong(
                expected, -1, std::memory_order_acq_rel))
        {
            pendingMidiNudgeValues[index].store(
                -1, std::memory_order_release);
            midiNudgeFirstValues[index].store(
                -1, std::memory_order_release);
            midiNudgeLastValues[index] = -1;
        }
    }
    const auto ccIndex = static_cast<size_t>(cc);
    midiCcParameterIndices[ccIndex].store(
        parameterIndex, std::memory_order_release);
    pendingMidiCcValues[ccIndex].store(
        -1, std::memory_order_release);
    pendingMidiNudgeValues[ccIndex].store(
        -1, std::memory_order_release);
    midiNudgeFirstValues[ccIndex].store(
        -1, std::memory_order_release);
    midiNudgeLastValues[ccIndex] = -1;
    midiLearnTargetParameterIndex.store(-1, std::memory_order_release);
    midiMappingsDirty.store(true, std::memory_order_release);
    midiMappingRevision.fetch_add(1, std::memory_order_acq_rel);

    if (parameterIndex == sequencerStepNudgeMidiTarget
        || parameterIndex == sequencerGateNudgeMidiTarget)
    {
        // The learning gesture supplies the absolute starting position and
        // must not rotate the sequence. Later values use signed differences.
        midiNudgeFirstValues[ccIndex].store(
            value, std::memory_order_release);
        midiNudgeLastValues[ccIndex] = value;
    }
    else
    {
        applyMidiLearnValue(parameterIndex, value);
    }
    return true;
}

int AfterglowAudioProcessor::getMidiCcForParameter(
    const juce::String& parameterId) const noexcept
{
    const int parameterIndex = midiTargetIndexForId(parameterId);
    if (parameterIndex == unmappedMidiTarget)
        return -1;

    for (int cc = 0; cc < static_cast<int>(midiCcParameterIndices.size());
         ++cc)
        if (midiCcParameterIndices[static_cast<size_t>(cc)].load(
                std::memory_order_acquire) == parameterIndex)
            return cc;
    return -1;
}

void AfterglowAudioProcessor::clearMidiMapping(
    const juce::String& parameterId) noexcept
{
    const int parameterIndex = midiTargetIndexForId(parameterId);
    if (parameterIndex == unmappedMidiTarget)
        return;

    bool changed = false;
    for (size_t index = 0; index < midiCcParameterIndices.size(); ++index)
    {
        auto& mapping = midiCcParameterIndices[index];
        int expected = parameterIndex;
        if (mapping.compare_exchange_strong(
                expected, -1, std::memory_order_acq_rel))
        {
            pendingMidiNudgeValues[index].store(
                -1, std::memory_order_release);
            midiNudgeFirstValues[index].store(
                -1, std::memory_order_release);
            midiNudgeLastValues[index] = -1;
            changed = true;
        }
    }
    if (changed)
    {
        midiMappingsDirty.store(true, std::memory_order_release);
        midiMappingRevision.fetch_add(1, std::memory_order_acq_rel);
    }
}

void AfterglowAudioProcessor::processMidiControllers(
    const juce::MidiBuffer& midi) noexcept
{
    for (const auto metadata : midi)
    {
        const auto message = metadata.getMessage();
        if (! message.isController())
            continue;

        const int cc = juce::jlimit(0, 127, message.getControllerNumber());
        const int value = juce::jlimit(0, 127,
                                      message.getControllerValue());
        const uint32_t previousToken = lastMidiCcToken.load(
            std::memory_order_relaxed);
        const uint32_t sequence = ((previousToken >> 14) + 1u) & 0x3ffffu;
        lastMidiCcToken.store((sequence << 14)
                                | (static_cast<uint32_t>(cc) << 7)
                                | static_cast<uint32_t>(value),
                              std::memory_order_release);

        // While a destination is armed, the captured CC is the learning
        // gesture itself. Do not also apply its previous mapping; assignment
        // on the message thread will either use this absolute position as the
        // nudge baseline or apply it once to the newly learned parameter.
        if (midiLearnTargetParameterIndex.load(
                std::memory_order_acquire) != unmappedMidiTarget)
            continue;

        const int parameterIndex =
            midiCcParameterIndices[static_cast<size_t>(cc)].load(
                std::memory_order_acquire);
        if (parameterIndex != unmappedMidiTarget)
        {
            if (parameterIndex == sequencerStepNudgeMidiTarget
                || parameterIndex == sequencerGateNudgeMidiTarget)
            {
                const auto ccIndex = static_cast<size_t>(cc);
                int unset = -1;
                (void) midiNudgeFirstValues[ccIndex]
                    .compare_exchange_strong(
                        unset, value, std::memory_order_acq_rel);
                pendingMidiNudgeValues[ccIndex].store(
                    value, std::memory_order_release);
            }
            else
            {
                pendingMidiCcValues[static_cast<size_t>(cc)].store(
                    value, std::memory_order_release);
            }
            triggerAsyncUpdate();
        }
    }
}

void AfterglowAudioProcessor::handleAsyncUpdate()
{
    const auto expired = freezeExpiredGeneration.exchange(0, std::memory_order_acq_rel);
    if (expired != 0 && expired == freezeGeneration.load(std::memory_order_acquire)
        && load(raw.freeze) > 0.5f)
        if (auto* parameter = parameters.getParameter(ParameterIds::freeze))
            parameter->setValueNotifyingHost(0.0f);

    for (int cc = 0; cc < static_cast<int>(pendingMidiCcValues.size()); ++cc)
    {
        const int parameterIndex =
            midiCcParameterIndices[static_cast<size_t>(cc)].load(
                std::memory_order_acquire);
        if (parameterIndex == sequencerStepNudgeMidiTarget
            || parameterIndex == sequencerGateNudgeMidiTarget)
        {
            const auto ccIndex = static_cast<size_t>(cc);
            const int current = pendingMidiNudgeValues[ccIndex]
                .exchange(-1, std::memory_order_acq_rel);
            if (current < 0)
                continue;

            const int previous = midiNudgeLastValues[ccIndex] >= 0
                ? midiNudgeLastValues[ccIndex]
                : midiNudgeFirstValues[ccIndex].load(
                    std::memory_order_acquire);
            midiNudgeLastValues[ccIndex] = current;
            const int displacement = previous >= 0
                ? absoluteNudgeDelta(previous, current) : 0;
            if (displacement != 0)
                nudgeSequencerPattern(
                    parameterIndex == sequencerGateNudgeMidiTarget,
                    displacement);
            continue;
        }

        const int value = pendingMidiCcValues[static_cast<size_t>(cc)]
            .exchange(-1, std::memory_order_acq_rel);
        if (value < 0)
            continue;

        if (parameterIndex != unmappedMidiTarget)
            applyMidiLearnValue(parameterIndex, value);
    }
}

void AfterglowAudioProcessor::nudgeSequencerPattern(
    bool gates, int displacement)
{
    constexpr int count = afterglow::sequencer::stepCount;
    if (displacement % count == 0)
        return;

    std::array<juce::RangedAudioParameter*, count> cells {};
    std::array<float, count> values {};
    for (int index = 0; index < count; ++index)
    {
        cells[static_cast<size_t>(index)] = parameters.getParameter(
            gates ? afterglow::sequencer::gateStepParameterId(index)
                  : afterglow::sequencer::stepParameterId(index));
        auto* parameter = cells[static_cast<size_t>(index)];
        if (parameter == nullptr)
            return;
        values[static_cast<size_t>(index)] = parameter->convertFrom0to1(
            parameter->getValue());
    }

    for (int index = 0; index < count; ++index)
    {
        auto* parameter = cells[static_cast<size_t>(index)];
        const auto source = static_cast<size_t>(nudgeSourceIndex(
            index, displacement, count));
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(
            parameter->convertTo0to1(values[source]));
        parameter->endChangeGesture();
    }
}

void AfterglowAudioProcessor::loadDefaultInterfacePreferences()
{
    juce::StringArray lines;
    lines.addLines(getSettingsDirectory().getChildFile("Settings.ini")
                       .loadFileAsString());
    bool inGuiSection = false;
    for (auto line : lines)
    {
        line = line.trim();
        if (line.startsWithChar('['))
        {
            inGuiSection = line.equalsIgnoreCase("[GUI]");
            continue;
        }
        if (! inGuiSection)
            continue;

        const auto key = line.upToFirstOccurrenceOf("=", false, false)
                             .trim();
        if (key.equalsIgnoreCase("ScalePercent"))
            setEditorZoomPercent(
                line.fromFirstOccurrenceOf("=", false, false)
                    .trim().getIntValue());
    }

    const auto xml = juce::XmlDocument::parse(
        getSettingsDirectory().getChildFile("SequencerColour.xml"));
    if (xml == nullptr || ! xml->hasTagName("SequencerColour"))
        return;

    std::array<float, 3> values {};
    for (size_t index = 0; index < values.size(); ++index)
    {
        if (! xml->hasAttribute(sequencerColourIds[index]))
            return;
        const double value = xml->getDoubleAttribute(
            sequencerColourIds[index]);
        const double minimum = index == 2 ? 0.2 : 0.0;
        if (! std::isfinite(value) || value < minimum - 0.00001
            || value > 1.0)
            return;
        values[index] = static_cast<float>(value);
    }

    for (size_t index = 0; index < values.size(); ++index)
        defaultSequencerColour[index].store(values[index],
                                            std::memory_order_relaxed);
    hasDefaultSequencerColour.store(true, std::memory_order_release);
    applyDefaultSequencerColour();
}

bool AfterglowAudioProcessor::isSequencerColourLocked() const
{
    if (! hasDefaultSequencerColour.load(std::memory_order_acquire))
        return false;

    for (size_t index = 0; index < sequencerColourIds.size(); ++index)
    {
        const auto* value = parameters.getRawParameterValue(
            sequencerColourIds[index]);
        if (value == nullptr
            || std::abs(value->load(std::memory_order_relaxed)
                        - defaultSequencerColour[index].load(
                            std::memory_order_relaxed)) > 0.00049f)
        {
            colourLockSuppressed.store(false, std::memory_order_relaxed);
            return false;
        }
    }
    return ! colourLockSuppressed.load(std::memory_order_relaxed);
}

void AfterglowAudioProcessor::applyDefaultSequencerColour()
{
    if (! hasDefaultSequencerColour.load(std::memory_order_acquire))
        return;
    for (size_t index = 0; index < sequencerColourIds.size(); ++index)
        setParameterActualValue(
            parameters, sequencerColourIds[index],
            defaultSequencerColour[index].load(std::memory_order_relaxed));
}

bool AfterglowAudioProcessor::toggleSequencerColourLock()
{
    if (isSequencerColourLocked())
    {
        colourLockSuppressed.store(true, std::memory_order_relaxed);
        return true;
    }

    std::array<float, 3> values {};
    juce::XmlElement xml("SequencerColour");
    for (size_t index = 0; index < values.size(); ++index)
    {
        const auto* value = parameters.getRawParameterValue(
            sequencerColourIds[index]);
        if (value == nullptr)
            return false;
        values[index] = value->load(std::memory_order_relaxed);
        xml.setAttribute(sequencerColourIds[index],
                         static_cast<double>(values[index]));
    }

    const juce::TemporaryFile temporary(
        getSettingsDirectory().getChildFile("SequencerColour.xml"));
    if (! xml.writeTo(temporary.getFile())
        || ! temporary.overwriteTargetFileWithTemporary())
        return false;

    for (size_t index = 0; index < values.size(); ++index)
        defaultSequencerColour[index].store(values[index],
                                            std::memory_order_relaxed);
    hasDefaultSequencerColour.store(true, std::memory_order_release);
    colourLockSuppressed.store(false, std::memory_order_relaxed);
    return true;
}

uint32_t AfterglowAudioProcessor::getSequenceSelectionRevision() noexcept
{
    if (resetSequenceSelection.exchange(false, std::memory_order_acq_rel))
    {
        selectedWaveform = -1;
        selectedUserSequence.clear();
        ++sequenceSelectionRevision;
    }
    return sequenceSelectionRevision;
}

void AfterglowAudioProcessor::refreshUserSequences()
{
    (void) getSequenceSelectionRevision();
    userSequenceRefreshTime = juce::Time::getMillisecondCounter();
    juce::Array<juce::File> files;
    getSequencesDirectory().findChildFiles(
        files, juce::File::findFiles, false, "*.agseq");
    std::sort(files.begin(), files.end(),
        [] (const juce::File& left, const juce::File& right)
        {
            return left.getFileNameWithoutExtension().compareNatural(
                       right.getFileNameWithoutExtension(), true) < 0;
        });
    if (userSequenceFiles != files)
    {
        userSequenceFiles = std::move(files);
        ++sequenceSelectionRevision;
    }

    bool selectedFileStillExists = false;
    for (const auto& file : userSequenceFiles)
        if (file.getFullPathName() == selectedUserSequence)
        {
            selectedFileStillExists = true;
            break;
        }
    if (! selectedFileStillExists && selectedUserSequence.isNotEmpty())
    {
        selectedUserSequence.clear();
        ++sequenceSelectionRevision;
    }
}

void AfterglowAudioProcessor::selectWaveform(int index)
{
    (void) getSequenceSelectionRevision();
    if (index < 0 || index >= 14)
        return;

    const auto* bipolarValue = parameters.getRawParameterValue(
        "sequencerBipolar");
    const bool bipolar = bipolarValue != nullptr
        && bipolarValue->load(std::memory_order_relaxed) >= 0.5f;
    const auto values = afterglow::sequencer::makeWaveform(
        static_cast<afterglow::sequencer::Waveform>(index), bipolar);
    for (int step = 0; step < afterglow::sequencer::stepCount; ++step)
        setParameterActualValue(
            parameters, afterglow::sequencer::stepParameterId(step),
            values[static_cast<size_t>(step)]);

    selectedWaveform = index;
    selectedUserSequence.clear();
    ++sequenceSelectionRevision;
}

bool AfterglowAudioProcessor::selectUserSequence(int index)
{
    (void) getSequenceSelectionRevision();
    if (! juce::isPositiveAndBelow(index, userSequenceFiles.size()))
        return false;

    const auto file = userSequenceFiles[index];
    const auto xml = juce::XmlDocument::parse(file);
    if (xml == nullptr || ! xml->hasTagName("AfterglowSequence"))
        return false;

    if (xml->hasAttribute("gateShort"))
        setParameterActualValue(
            parameters, "sequencerGateShortLength",
            static_cast<float>(xml->getDoubleAttribute("gateShort", 0.50)));
    if (xml->hasAttribute("gateLong"))
        setParameterActualValue(
            parameters, "sequencerGateLongLength",
            static_cast<float>(xml->getDoubleAttribute("gateLong", 0.90)));

    for (auto* element : xml->getChildWithTagNameIterator("Step"))
    {
        const int step = element->getIntAttribute("index", -1);
        if (! juce::isPositiveAndBelow(step,
                                       afterglow::sequencer::stepCount))
            continue;
        setParameterActualValue(
            parameters, afterglow::sequencer::stepParameterId(step),
            static_cast<float>(element->getDoubleAttribute("value", 1.0)));
        if (element->hasAttribute("gate"))
            setParameterActualValue(
                parameters, afterglow::sequencer::gateStepParameterId(step),
                static_cast<float>(element->getDoubleAttribute(
                    "gate", static_cast<double>(static_cast<int>(
                        afterglow::sequencer::GateStepMode::rest)))));
    }

    selectedUserSequence = file.getFullPathName();
    selectedWaveform = -1;
    ++sequenceSelectionRevision;
    return true;
}

void AfterglowAudioProcessor::applyMidiLearnValue(
    int targetIndex, int value)
{
    (void) getSequenceSelectionRevision();
    value = juce::jlimit(0, 127, value);

    if (targetIndex == waveformMidiTarget)
    {
        const int index = value * 14 / 128;
        if (index != selectedWaveform)
            selectWaveform(index);
        return;
    }
    if (targetIndex == userWaveformMidiTarget)
    {
        if (juce::Time::getMillisecondCounter() - userSequenceRefreshTime
            >= 1000u)
            refreshUserSequences();
        const int count = userSequenceFiles.size();
        if (count == 0)
            return;
        const int index = static_cast<int>(
            static_cast<std::int64_t>(value) * count / 128);
        if (userSequenceFiles[index].getFullPathName()
            != selectedUserSequence)
            selectUserSequence(index);
        return;
    }

    const auto& processorParameters = getParameters();
    if (! juce::isPositiveAndBelow(targetIndex,
                                   processorParameters.size()))
        return;
    auto* parameter = dynamic_cast<juce::RangedAudioParameter*>(
        processorParameters[targetIndex]);
    if (parameter == nullptr)
        return;
    const float rawNormalised = static_cast<float>(value) / 127.0f;
    const float snapped = parameter->convertTo0to1(
        parameter->convertFrom0to1(rawNormalised));
    if (! juce::approximatelyEqual(parameter->getValue(), snapped))
        parameter->setValueNotifyingHost(snapped);

}

void AfterglowAudioProcessor::loadMidiMappings()
{
    const auto file = getSettingsDirectory().getChildFile("MidiLearn.ini");
    if (! file.existsAsFile())
        return;

    juce::StringArray lines;
    lines.addLines(file.loadFileAsString());
    for (auto line : lines)
    {
        line = line.trim();
        if (! line.startsWithIgnoreCase("CC"))
            continue;
        const int separator = line.indexOfChar('=');
        if (separator <= 2)
            continue;
        const int cc = line.substring(2, separator).getIntValue();
        const int parameterIndex = midiTargetIndexForId(
            line.substring(separator + 1).trim());
        if (cc >= 0
            && cc < static_cast<int>(midiCcParameterIndices.size())
            && parameterIndex != unmappedMidiTarget)
            midiCcParameterIndices[static_cast<size_t>(cc)].store(
                parameterIndex, std::memory_order_relaxed);
    }
}

void AfterglowAudioProcessor::saveMidiMappings()
{
    const auto directory = getSettingsDirectory();
    if (! directory.isDirectory() && directory.createDirectory().failed())
        return;

    juce::String text;
    text << "; Afterglow MIDI CC assignments\r\n[MIDI Learn]\r\n";
    for (int cc = 0; cc < static_cast<int>(midiCcParameterIndices.size());
         ++cc)
    {
        const int parameterIndex =
            midiCcParameterIndices[static_cast<size_t>(cc)].load(
                std::memory_order_acquire);
        const auto targetId = midiTargetIdForIndex(parameterIndex);
        if (targetId.isNotEmpty())
            text << "CC" << cc << "=" << targetId << "\r\n";
    }

    if (directory.getChildFile("MidiLearn.ini").replaceWithText(text))
        midiMappingsDirty.store(false, std::memory_order_release);
}

void AfterglowAudioProcessor::saveMidiMappingsIfNeeded()
{
    if (midiMappingsDirty.load(std::memory_order_acquire))
        saveMidiMappings();
}

juce::File AfterglowAudioProcessor::getDataDirectory()
{
#if JUCE_WINDOWS
    std::array<wchar_t, 32768> modulePath {};
    const auto moduleHandle = static_cast<HMODULE>(
        juce::Process::getCurrentModuleInstanceHandle());

    if (moduleHandle != nullptr)
    {
        const auto pathLength = ::GetModuleFileNameW(
            moduleHandle, modulePath.data(),
            static_cast<DWORD>(modulePath.size()));
        if (pathLength > 0 && pathLength < modulePath.size() - 1)
        {
            const juce::File moduleFile(juce::String(modulePath.data()));
            auto folder = moduleFile.getParentDirectory();
            for (int depth = 0; depth < 6; ++depth)
            {
                if (folder.hasFileExtension(".vst3"))
                    return resolveDataDirectory(folder.getParentDirectory());

                const auto parent = folder.getParentDirectory();
                if (parent == folder)
                    break;
                folder = parent;
            }
            return resolveDataDirectory(moduleFile.getParentDirectory());
        }
    }
#endif
    return resolveDataDirectory(
        juce::File::getSpecialLocation(juce::File::currentApplicationFile)
            .getParentDirectory());
}

juce::File AfterglowAudioProcessor::getSettingsDirectory()
{
    return getDataDirectory().getChildFile("Settings");
}

juce::File AfterglowAudioProcessor::getPresetsDirectory()
{
    return getDataDirectory().getChildFile("Presets");
}

juce::File AfterglowAudioProcessor::getSequencesDirectory()
{
    return getDataDirectory().getChildFile("Sequences");
}

bool AfterglowAudioProcessor::migrateStateToCurrentSchema(
    juce::ValueTree& state)
{
    const int sourceSchema = static_cast<int>(
        state.getProperty("schemaVersion", 0));
    if (sourceSchema == stateSchemaVersion)
        return true;

    if (sourceSchema < 32 || sourceSchema > stateSchemaVersion)
        return false;

    const auto addParameterIfMissing = [&state] (const char* id, float value)
    {
        for (int childIndex = 0; childIndex < state.getNumChildren();
             ++childIndex)
        {
            if (state.getChild(childIndex).getProperty("id").toString() == id)
                return;
        }

        juce::ValueTree parameter("PARAM");
        parameter.setProperty("id", id, nullptr);
        parameter.setProperty("value", value, nullptr);
        state.addChild(parameter, -1, nullptr);
    };

    const auto parameterValue = [&state] (const char* id, float fallback)
    {
        for (int childIndex = 0; childIndex < state.getNumChildren();
             ++childIndex)
        {
            const auto child = state.getChild(childIndex);
            if (child.getProperty("id").toString() == id)
                return static_cast<float>(child.getProperty("value", fallback));
        }

        return fallback;
    };

    if (sourceSchema == 32)
    {
        // Schema 33 added only the two independent Ghost controls.  A 14 Hz
        // left/right separation exactly retains schema 32's fixed +/-7 Hz sound.
        addParameterIfMissing(ParameterIds::ghostShift, defaultGhostShiftHz);
        addParameterIfMissing(ParameterIds::ghostDetune, defaultGhostDetuneHz);
    }

    // Schema 34 records the source delay topology independently of its
    // materialised timing controls.  Existing public states can distinguish
    // every established page except Ratio, which previously had no stored
    // identity and therefore remains ordinary Dual timing until reconverted.
    int inferredStyle = DelayStyleIndex::dual;
    if (parameterValue(ParameterIds::multiTap, 0.0f) >= 0.5f)
        inferredStyle = DelayStyleIndex::quad;
    else if (parameterValue(ParameterIds::pingPong, 0.0f) >= 0.5f)
        inferredStyle = DelayStyleIndex::pingPong;
    else if (parameterValue(ParameterIds::link, 0.0f) >= 0.5f)
        inferredStyle = DelayStyleIndex::single;
    addParameterIfMissing(ParameterIds::delayStyle,
                          static_cast<float>(inferredStyle));

    // Schema 35 adds the sequencer. Earlier public presets must always open
    // with a neutral sequence and no assigned targets, irrespective of the
    // sequencer state that happened to be active before the preset was loaded.
    if (sourceSchema < 35)
    {
        addParameterIfMissing("sequencerEnabled", 1.0f);
        addParameterIfMissing("sequencerHostSync", 1.0f);
        addParameterIfMissing("sequencerRate", 6.0f);
        addParameterIfMissing("sequencerStart", 1.0f);
        addParameterIfMissing("sequencerEnd",
                              static_cast<float>(afterglow::sequencer::stepCount));
        addParameterIfMissing("sequencerRangeLink", 0.0f);
        addParameterIfMissing("sequencerDirection", 0.0f);
        addParameterIfMissing("sequencerBipolar", 0.0f);
        addParameterIfMissing("sequencerAttack", 0.0f);
        addParameterIfMissing("sequencerRelease", 0.0f);
        addParameterIfMissing("sequencerPeak", 0.0f);
        addParameterIfMissing("sequencerMove", 0.0f);

        for (int step = 0; step < afterglow::sequencer::stepCount; ++step)
            addParameterIfMissing(
                afterglow::sequencer::stepParameterId(step).toRawUTF8(), 1.0f);

        for (int slot = 0; slot < afterglow::sequencer::targetSlotCount; ++slot)
        {
            addParameterIfMissing(
                afterglow::sequencer::targetParameterId(slot).toRawUTF8(), 0.0f);
            addParameterIfMissing(
                afterglow::sequencer::targetEnabledParameterId(slot).toRawUTF8(),
                1.0f);
        }
    }
    if (sourceSchema < 36)
    {
        for (int child = state.getNumChildren() - 1; child >= 0; --child)
        {
            const auto id = state.getChild(child).getProperty("id").toString();
            if (id.startsWith("seqDivision") || id.startsWith("seqSub"))
                state.removeChild(child, nullptr);
        }
    }
    if (sourceSchema < 37)
    {
        addParameterIfMissing(ParameterIds::echoOffset, 0.0f);
        addParameterIfMissing("sequencerHue", 0.5f);
        addParameterIfMissing("sequencerSaturation", 0.5f);
        addParameterIfMissing("sequencerLuminance", 0.5f);
    }
    if (sourceSchema < 39)
    {
        // Twin Tape was appended after every released mode.  Earlier states
        // receive neutral independent heads without changing any established
        // mode index or parameter value.
        addParameterIfMissing(ParameterIds::twinTapeSpeed1, 4.0f);
        addParameterIfMissing(ParameterIds::twinTapeSpeed2, 4.0f);
        addParameterIfMissing(ParameterIds::twinTapeAge1, 20.0f);
        addParameterIfMissing(ParameterIds::twinTapeShine1, 100.0f);
        addParameterIfMissing(ParameterIds::twinTapeAge2, 20.0f);
        addParameterIfMissing(ParameterIds::twinTapeShine2, 100.0f);
        addParameterIfMissing(ParameterIds::twinTapeGain1, 0.0f);
        addParameterIfMissing(ParameterIds::twinTapeGain2, 0.0f);
    }
    if (sourceSchema < 40)
    {
        // Per-target Depth was appended after every established parameter.
        // Full depth exactly retains the sound of all earlier presets.
        for (int slot = 0; slot < afterglow::sequencer::targetSlotCount;
             ++slot)
            addParameterIfMissing(
                afterglow::sequencer::targetDepthParameterId(slot).toRawUTF8(),
                1.0f);
    }
    if (sourceSchema < 41)
    {
        // The existing Bipolar Boolean remains untouched so released host
        // automation keeps its exact meaning.  This appended flag selects
        // the new downward direction only while Bipolar is off.
        addParameterIfMissing("sequencerUnipolarNegative", 0.0f);
    }
    if (sourceSchema < 42)
    {
        // Gate defaults to Rest on every step, which is a continuous 100%
        // input path and therefore preserves every established preset.
        addParameterIfMissing("sequencerGateShortLength", 0.50f);
        addParameterIfMissing("sequencerGateLongLength", 0.90f);
        for (int step = 0; step < afterglow::sequencer::stepCount; ++step)
            addParameterIfMissing(
                afterglow::sequencer::gateStepParameterId(step).toRawUTF8(),
                static_cast<float>(afterglow::sequencer::GateStepMode::rest));
    }
    if (sourceSchema < 43)
    {
        // Existing Gate patterns keep their established input-gating sound.
        addParameterIfMissing("sequencerGateMode", 0.0f);
    }
    state.setProperty("schemaVersion", stateSchemaVersion, nullptr);
    return true;
}

juce::Result AfterglowAudioProcessor::savePresetToFile(
    const juce::File& presetFile)
{
    if (presetFile == juce::File())
        return juce::Result::fail("No preset file was selected.");

    const auto parentDirectory = presetFile.getParentDirectory();
    const auto presetsDirectory = getPresetsDirectory();
    if (parentDirectory != presetsDirectory
        && ! parentDirectory.isAChildOf(presetsDirectory))
        return juce::Result::fail(
            "Presets must be saved inside the Afterglow Presets folder.");

    if (! parentDirectory.isDirectory()
        && parentDirectory.createDirectory().failed())
        return juce::Result::fail("The preset folder could not be created.");

    auto state = parameters.copyState();
    state.setProperty("schemaVersion", stateSchemaVersion, nullptr);
    state.removeProperty("currentPresetPath", nullptr);
    const auto xml = state.createXml();
    if (xml == nullptr)
        return juce::Result::fail("The current plugin state could not be encoded.");

    const juce::TemporaryFile temporaryFile(presetFile);
    if (! temporaryFile.getFile().replaceWithText(xml->toString()))
        return juce::Result::fail("The preset file could not be written.");
    if (! temporaryFile.overwriteTargetFileWithTemporary())
        return juce::Result::fail("The preset file could not be replaced safely.");

    parameters.state.setProperty("currentPresetPath",
                                 presetFile.getFullPathName(), nullptr);
    setSavedParameterState(state);
    return juce::Result::ok();
}

juce::Result AfterglowAudioProcessor::loadPresetFromFile(
    const juce::File& presetFile)
{
    if (! presetFile.existsAsFile())
        return juce::Result::fail("The preset file no longer exists.");

    const auto presetsDirectory = getPresetsDirectory();
    const auto parentDirectory = presetFile.getParentDirectory();
    if (parentDirectory != presetsDirectory
        && ! parentDirectory.isAChildOf(presetsDirectory))
        return juce::Result::fail(
            "Presets must be loaded from the Afterglow Presets folder.");

    const auto xml = juce::XmlDocument::parse(presetFile);
    if (xml == nullptr || ! xml->hasTagName(parameters.state.getType()))
        return juce::Result::fail("This is not an Afterglow preset.");

    auto restored = juce::ValueTree::fromXml(*xml);
    if (! migrateStateToCurrentSchema(restored))
        return juce::Result::fail(
            "This preset was not created by the current Afterglow version.");

    const bool keepDefaultColour = isSequencerColourLocked();
    restored.removeProperty("currentPresetPath", nullptr);
    restored.removeProperty("editorZoomPercent", nullptr);
    restored.removeProperty("colourLockSuppressed", nullptr);
    setSavedParameterState(restored);
    parameters.replaceState(restored);
    colourLockSuppressed.store(false, std::memory_order_relaxed);
    if (keepDefaultColour)
        applyDefaultSequencerColour();
    resetSequenceSelection.store(true, std::memory_order_release);
    pendingProcessingReset.store(true, std::memory_order_release);
    parameters.state.setProperty("currentPresetPath",
                                 presetFile.getFullPathName(), nullptr);
    return juce::Result::ok();
}

juce::File AfterglowAudioProcessor::getCurrentPresetFile() const
{
    const auto path = parameters.state.getProperty(
        "currentPresetPath", juce::String()).toString();
    return path.isEmpty() ? juce::File() : juce::File(path);
}

void AfterglowAudioProcessor::setSavedParameterState(
    const juce::ValueTree& state)
{
    const juce::ScopedLock lock(savedParameterStateLock);
    savedParameterState = state.createCopy();
    savedParameterState.removeProperty("currentPresetPath", nullptr);
}

std::optional<float> AfterglowAudioProcessor::getSavedParameterValue(
    const juce::String& parameterId) const
{
    const juce::ScopedLock lock(savedParameterStateLock);
    for (int index = 0; index < savedParameterState.getNumChildren(); ++index)
    {
        const auto child = savedParameterState.getChild(index);
        if (child.getProperty("id").toString() != parameterId)
            continue;

        const float value = child.getProperty("value").toString().getFloatValue();
        return std::isfinite(value) ? std::optional<float>(value)
                                    : std::nullopt;
    }

    return std::nullopt;
}

juce::AudioProcessorValueTreeState::ParameterLayout AfterglowAudioProcessor::createParameterLayout()
{
    using APF = juce::AudioParameterFloat;
    using APB = juce::AudioParameterBool;
    using APC = juce::AudioParameterChoice;
    using API = juce::AudioParameterInt;

    std::vector<std::unique_ptr<juce::RangedAudioParameter>> layout;
    const auto percentageAttributes = juce::AudioParameterFloatAttributes().withLabel("%");
    const auto targetDepthAttributes = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float value, int)
        {
            return juce::String(juce::roundToInt(value * 100.0f)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.getFloatValue() * 0.01f;
        });
    const auto millisecondAttributes = juce::AudioParameterFloatAttributes()
        .withLabel("ms")
        .withStringFromValueFunction([](float value, int)
        {
            return juce::String(value, value < 100.0f ? 1 : 0) + " ms";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.getFloatValue();
        });
    const auto frequencyAttributes = juce::AudioParameterFloatAttributes()
        .withLabel("Hz")
        .withStringFromValueFunction([](float value, int)
        {
            const int decimalPlaces = value < 1.0f ? 2 : 1;
            return juce::String(value, decimalPlaces) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.getFloatValue();
        });
    const auto semitoneAttributes = juce::AudioParameterFloatAttributes()
        .withLabel("st")
        .withStringFromValueFunction([](float value, int)
        {
            const auto sign = value > 0.0f ? "+" : "";
            return juce::String(sign) + juce::String(value, 2) + " st";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.getFloatValue();
        });
    const auto pitchDetuneAttributes = juce::AudioParameterFloatAttributes()
        .withLabel("st")
        .withStringFromValueFunction([](float value, int)
        {
            const auto sign = value > 0.0f ? "+" : "";
            return juce::String(sign) + juce::String(value, 3) + " st";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.getFloatValue();
        });
    const auto stageAttributes = juce::AudioParameterFloatAttributes()
        .withLabel("stages")
        .withStringFromValueFunction([](float value, int)
        {
            return juce::String(juce::roundToInt(value));
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return static_cast<float>(text.getIntValue());
        });
    const auto twinTapeSpeedAttributes =
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float value, int)
            {
                static constexpr std::array<const char*, 6> names
                {
                    "REV FAST", "REV NORM", "REV SLOW",
                    "SLOW", "NORMAL", "FAST"
                };
                const int index = juce::jlimit(
                    0, static_cast<int>(names.size()) - 1,
                    static_cast<int>(std::lround(value)));
                return juce::String(names[static_cast<size_t>(index)]);
            })
            .withValueFromStringFunction([](const juce::String& text)
            {
                const auto value = text.trim().toUpperCase();
                if (value.contains("REV") && value.contains("FAST")) return 0.0f;
                if (value.contains("REV") && value.contains("NORM")) return 1.0f;
                if (value.contains("REV")) return 2.0f;
                if (value.contains("SLOW")) return 3.0f;
                if (value.contains("FAST")) return 5.0f;
                return 4.0f;
            });
    auto outputRange = juce::NormalisableRange<float>(-24.0f, 12.0f, 0.1f);
    outputRange.setSkewForCentre(0.0f);
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::timeL, 1), "Left Time", juce::NormalisableRange<float>(1.0f, 2000.0f, 0.1f, 0.45f), 375.0f, millisecondAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::timeR, 1), "Right Time", juce::NormalisableRange<float>(1.0f, 2000.0f, 0.1f, 0.45f), 500.0f, millisecondAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::echoOffset, 1), "Echo Offset", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f, percentageAttributes));
    layout.push_back(std::make_unique<APB>(juce::ParameterID(ParameterIds::link, 1), "Link Left and Right Time", false));
    layout.push_back(std::make_unique<APB>(juce::ParameterID(ParameterIds::syncL, 1), "Left Tempo Sync", false));
    layout.push_back(std::make_unique<APB>(juce::ParameterID(ParameterIds::syncR, 1), "Right Tempo Sync", false));
    layout.push_back(std::make_unique<APB>(juce::ParameterID(ParameterIds::pingPong, 1), "Ping Pong", false));
    layout.push_back(std::make_unique<APC>(juce::ParameterID(ParameterIds::delayStyle, 1), "Delay Style", juce::StringArray{ "Single", "Dual", "Ratio", "Ping Pong", "Quad" }, DelayStyleIndex::dual));
    jassert(tempoDivisionNames.size() == static_cast<int>(tempoDivisionBeats.size()));
    layout.push_back(std::make_unique<APC>(juce::ParameterID(ParameterIds::divisionL, 1), "Left Division", tempoDivisionNames, defaultLeftDivision));
    layout.push_back(std::make_unique<APC>(juce::ParameterID(ParameterIds::divisionR, 1), "Right Division", tempoDivisionNames, defaultRightDivision));
    layout.push_back(std::make_unique<APB>(juce::ParameterID(ParameterIds::multiTap, 1), "Multi-Tap Timing", false));
    layout.push_back(std::make_unique<APB>(juce::ParameterID(ParameterIds::multiTapSync, 1), "Multi-Tap Tempo Sync", false));
    for (size_t tap = 0; tap < multiTapCount; ++tap)
    {
        const auto tapNumber = juce::String(static_cast<int>(tap) + 1);
        layout.push_back(std::make_unique<APF>(
            juce::ParameterID(ParameterIds::tapTime[tap], 1),
            "Tap " + tapNumber + " Time",
            juce::NormalisableRange<float>(1.0f, 2000.0f, 0.1f, 0.45f),
            defaultTapTimesMs[tap], millisecondAttributes));
        layout.push_back(std::make_unique<APC>(
            juce::ParameterID(ParameterIds::tapDivision[tap], 1),
            "Tap " + tapNumber + " Division", tempoDivisionNames,
            defaultTapDivisions[tap]));
        layout.push_back(std::make_unique<APF>(
            juce::ParameterID(ParameterIds::tapPan[tap], 1),
            "Tap " + tapNumber + " Pan",
            juce::NormalisableRange<float>(-100.0f, 100.0f, 0.1f),
            defaultTapPans[tap], percentageAttributes));
        layout.push_back(std::make_unique<APF>(
            juce::ParameterID(ParameterIds::tapLevel[tap], 1),
            "Tap " + tapNumber + " Level",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f),
            defaultTapLevels[tap], percentageAttributes));
        layout.push_back(std::make_unique<APB>(
            juce::ParameterID(ParameterIds::tapEnabled[tap], 1),
            "Tap " + tapNumber + " Enabled", true));
    }
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::feedback, 1), "Feedback", juce::NormalisableRange<float>(0.0f, maximumFeedback * 100.0f, 0.1f), 35.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::cross, 1), "Cross Feedback", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::spread, 1), "Spread", juce::NormalisableRange<float>(-100.0f, 100.0f, 0.1f), 100.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::duck, 1), "Duck Amount", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::duckAttack, 1), "Duck Attack", juce::NormalisableRange<float>(1.0f, 500.0f, 1.0f, 0.45f), 20.0f, millisecondAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::duckRelease, 1), "Duck Release", juce::NormalisableRange<float>(20.0f, 3000.0f, 1.0f, 0.45f), 400.0f, millisecondAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::diffusionAmount, 1), "Diffusion Amount", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::diffusionSize, 1), "Diffusion Size", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::modulationAmount, 1), "Modulation Amount", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::modulationRate, 1), "Modulation Rate", juce::NormalisableRange<float>(0.02f, 10.0f, 0.01f, 0.35f), 0.30f, frequencyAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::pitchShift, 1), "Pitch Shift", juce::NormalisableRange<float>(-maximumPitchShiftSemitones, maximumPitchShiftSemitones, 0.01f), defaultPitchShiftSemitones, semitoneAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::pitchDetune, 1), "Pitch Detune", juce::NormalisableRange<float>(-maximumPitchDetuneSemitones, maximumPitchDetuneSemitones, 0.001f), 0.0f, pitchDetuneAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::ghostShift, 1), "Ghost Frequency Shift", makeGhostShiftRange(), defaultGhostShiftHz, frequencyAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::ghostDetune, 1), "Ghost Frequency Detune", juce::NormalisableRange<float>(0.0f, maximumGhostDetuneHz, 0.1f, 0.35f), defaultGhostDetuneHz, frequencyAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::phaserResonance, 1), "Phaser Resonance", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 30.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::phaserStages, 1), "Phaser Stages", juce::NormalisableRange<float>(2.0f, 12.0f, 2.0f), 12.0f, stageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::pitchMix, 1), "Pitch Mix", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::mix, 1), "Mix", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 35.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::lowCut, 1), "Low Cut", juce::NormalisableRange<float>(10.0f, 2000.0f, 1.0f, 0.35f), 10.0f));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::highCut, 1), "High Cut", juce::NormalisableRange<float>(200.0f, 20000.0f, 1.0f, 0.4f), 20000.0f));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::output, 1), "Output", outputRange, 0.0f, juce::AudioParameterFloatAttributes().withLabel("dB")));
    layout.push_back(std::make_unique<APB>(juce::ParameterID(ParameterIds::bypass, 1), "Bypass", false));
    layout.push_back(std::make_unique<APB>(juce::ParameterID(ParameterIds::freeze, 1), "Freeze", false));
    layout.push_back(std::make_unique<APB>(juce::ParameterID(ParameterIds::freezeToggle, 1), "Freeze Toggle Mode", false));
    auto freezeTimeRange = freezeTimeTravelRange();
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::freezeTime, 1), "Freeze Time", freezeTimeRange, 0.0f,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float value, int) { return value <= 0.0f ? juce::String("INF") : juce::String(value, 1) + " s"; })
            .withValueFromStringFunction([](const juce::String& text) { return text.trim().equalsIgnoreCase("INF") ? 0.0f : text.getFloatValue(); })));
    auto freezeBufferRange = juce::NormalisableRange<float>(afterglow::freeze::freezeBufferMin,
        afterglow::freeze::freezeBufferMax, 1.0f);
    freezeBufferRange.setSkewForCentre(200.0f);
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::freezeBuffer, 1), "Freeze Buffer",
        freezeBufferRange, afterglow::freeze::freezeBufferMax,
        juce::AudioParameterFloatAttributes().withLabel("ms")));
    layout.push_back(std::make_unique<APB>(juce::ParameterID(ParameterIds::freezeSync, 1), "Freeze Sync", false));
    layout.push_back(std::make_unique<APC>(juce::ParameterID(ParameterIds::mode, 1), "Mode", juce::StringArray{ "Digital", "Tape I", "Brigade", "HiFi", "Ghost", "Pitch", "Pitch Rev", "LoFi", "Crystal", "Phaser", "Pitch Lush", "Chromatic", "Analogue", "Chaotic", "Pure Reverse", "Chaotic Rev", "Forward Rev", "Tape II", "Colour", "Twin Tape", "Grain" }, 0));
    layout.push_back(std::make_unique<APC>(juce::ParameterID(ParameterIds::distortionType, 1), "Distortion Type", juce::StringArray{ "Soft Clip", "Saturation", "Tube", "Rectify", "Crackle", "Lightning", "Amp", "Bumpy", "Asym", "Razor", "Pixelated", "Comb", "Stressed", "Samurai", "Fresh", "Hard Clip", "Fuzz" }, 0));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::drive, 1), "Distortion Amount", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::age, 1), "Age", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 30.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::wow, 1), "Wow", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::flutter, 1), "Flutter", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(
        juce::ParameterID(ParameterIds::twinTapeSpeed1, 1),
        "Twin Tape I Speed", juce::NormalisableRange<float>(0.0f, 5.0f, 1.0f),
        4.0f, twinTapeSpeedAttributes));
    layout.push_back(std::make_unique<APF>(
        juce::ParameterID(ParameterIds::twinTapeSpeed2, 1),
        "Twin Tape II Speed", juce::NormalisableRange<float>(0.0f, 5.0f, 1.0f),
        4.0f, twinTapeSpeedAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::twinTapeAge1, 1), "Twin Tape I Age", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 20.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::twinTapeShine1, 1), "Twin Tape I Shine", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::twinTapeAge2, 1), "Twin Tape II Age", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 20.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::twinTapeShine2, 1), "Twin Tape II Shine", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f, percentageAttributes));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::twinTapeGain1, 1), "Twin Tape I Gain", juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f, juce::AudioParameterFloatAttributes().withLabel("dB")));
    layout.push_back(std::make_unique<APF>(juce::ParameterID(ParameterIds::twinTapeGain2, 1), "Twin Tape II Gain", juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f, juce::AudioParameterFloatAttributes().withLabel("dB")));

    layout.push_back(std::make_unique<APB>(
        juce::ParameterID("sequencerEnabled", 1), "Sequencer Enabled", true));
    layout.push_back(std::make_unique<APB>(
        juce::ParameterID("sequencerHostSync", 1), "Sequencer Host Sync", true));
    layout.push_back(std::make_unique<APC>(
        juce::ParameterID("sequencerRate", 1), "Sequencer Rate",
        juce::StringArray { "1/128", "1/64T", "1/64", "1/32T",
                            "1/32", "1/16T", "1/16", "1/8T",
                            "1/8", "1/4T", "1/4", "1/2T",
                            "1/2", "1/1" }, 6));
    layout.push_back(std::make_unique<API>(
        juce::ParameterID("sequencerStart", 1), "Sequencer Start", 1,
        afterglow::sequencer::stepCount - 1, 1));
    layout.push_back(std::make_unique<API>(
        juce::ParameterID("sequencerEnd", 1), "Sequencer End", 2,
        afterglow::sequencer::stepCount,
        afterglow::sequencer::stepCount));
    layout.push_back(std::make_unique<APB>(
        juce::ParameterID("sequencerRangeLink", 1),
        "Sequencer Range Link", false));
    layout.push_back(std::make_unique<APC>(
        juce::ParameterID("sequencerDirection", 1), "Sequencer Direction",
        juce::StringArray { "Loop", "Bounce", "Reverse", "Played", "Random", "Once" }, 0));
    layout.push_back(std::make_unique<APB>(
        juce::ParameterID("sequencerBipolar", 1), "Sequencer Bipolar", false));
    layout.push_back(std::make_unique<APB>(
        juce::ParameterID("sequencerUnipolarNegative", 1),
        "Sequencer Unipolar Negative", false));
    layout.push_back(std::make_unique<APF>(
        juce::ParameterID("sequencerAttack", 1), "Sequencer Attack",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.0f,
        targetDepthAttributes));
    layout.push_back(std::make_unique<APF>(
        juce::ParameterID("sequencerRelease", 1), "Sequencer Release",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.0f,
        targetDepthAttributes));
    layout.push_back(std::make_unique<APF>(
        juce::ParameterID("sequencerPeak", 1), "Sequencer Depth",
        juce::NormalisableRange<float>(-1.0f, 1.0f, 0.001f), 0.0f));
    layout.push_back(std::make_unique<APF>(
        juce::ParameterID("sequencerMove", 1), "Sequencer Offset",
        juce::NormalisableRange<float>(-1.0f, 1.0f, 0.001f), 0.0f));
    layout.push_back(std::make_unique<APF>(
        juce::ParameterID("sequencerHue", 1), "Sequencer Hue",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.5f));
    layout.push_back(std::make_unique<APF>(
        juce::ParameterID("sequencerSaturation", 1),
        "Sequencer Saturation",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.5f));
    layout.push_back(std::make_unique<APF>(
        juce::ParameterID("sequencerLuminance", 1),
        "Sequencer Luminance",
        juce::NormalisableRange<float>(0.2f, 1.0f, 0.001f), 0.5f));

    for (int step = 0; step < afterglow::sequencer::stepCount; ++step)
    {
        layout.push_back(std::make_unique<APF>(
            juce::ParameterID(afterglow::sequencer::stepParameterId(step), 1),
            "Sequencer Step " + juce::String(step + 1),
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0001f), 1.0f));
    }

    juce::StringArray targetNames { "None" };
    for (const auto& target : afterglow::sequencer::targets)
        targetNames.add(target.displayName);
    for (int slot = 0; slot < afterglow::sequencer::targetSlotCount; ++slot)
    {
        layout.push_back(std::make_unique<APC>(
            juce::ParameterID(afterglow::sequencer::targetParameterId(slot), 1),
            "Sequencer Target " + juce::String(slot + 1), targetNames, 0));
        layout.push_back(std::make_unique<APB>(
            juce::ParameterID(
                afterglow::sequencer::targetEnabledParameterId(slot), 1),
            "Sequencer Target " + juce::String(slot + 1) + " Enabled", true));
    }

    // Append these after every released parameter so existing host automation
    // indices do not move.
    for (int slot = 0; slot < afterglow::sequencer::targetSlotCount; ++slot)
        layout.push_back(std::make_unique<APF>(
            juce::ParameterID(
                afterglow::sequencer::targetDepthParameterId(slot), 1),
            "Sequencer Target " + juce::String(slot + 1) + " Depth",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 1.0f,
            targetDepthAttributes));

    // Append Gate after every released parameter so existing host automation
    // indices remain stable.
    layout.push_back(std::make_unique<APF>(
        juce::ParameterID("sequencerGateShortLength", 1),
        "Sequencer Gate Short Length",
        juce::NormalisableRange<float>(0.10f, 0.60f, 0.01f), 0.50f,
        targetDepthAttributes));
    layout.push_back(std::make_unique<APF>(
        juce::ParameterID("sequencerGateLongLength", 1),
        "Sequencer Gate Long Length",
        juce::NormalisableRange<float>(0.65f, 0.95f, 0.01f), 0.90f,
        targetDepthAttributes));
    for (int step = 0; step < afterglow::sequencer::stepCount; ++step)
        layout.push_back(std::make_unique<APC>(
            juce::ParameterID(
                afterglow::sequencer::gateStepParameterId(step), 1),
            "Sequencer Gate Step " + juce::String(step + 1),
            juce::StringArray { "Off", "Short", "Long", "Rest" },
            static_cast<int>(afterglow::sequencer::GateStepMode::rest)));
    layout.push_back(std::make_unique<APC>(
        juce::ParameterID("sequencerGateMode", 1), "Sequencer Gate Mode",
        juce::StringArray { "Input", "Wet", "Feedback", "Off" }, 0));

    return { layout.begin(), layout.end() };
}

void AfterglowAudioProcessor::bindParameterPointers()
{
    const auto bind = [this](const char* id)
    {
        auto* value = parameters.getRawParameterValue(id);
        jassert(value != nullptr);
        return value;
    };

    raw.timeL = bind(ParameterIds::timeL);
    raw.timeR = bind(ParameterIds::timeR);
    raw.echoOffset = bind(ParameterIds::echoOffset);
    raw.link = bind(ParameterIds::link);
    raw.syncL = bind(ParameterIds::syncL);
    raw.syncR = bind(ParameterIds::syncR);
    raw.pingPong = bind(ParameterIds::pingPong);
    raw.delayStyle = bind(ParameterIds::delayStyle);
    raw.divisionL = bind(ParameterIds::divisionL);
    raw.divisionR = bind(ParameterIds::divisionR);
    raw.multiTap = bind(ParameterIds::multiTap);
    raw.multiTapSync = bind(ParameterIds::multiTapSync);
    for (size_t tap = 0; tap < multiTapCount; ++tap)
    {
        raw.tapTime[tap] = bind(ParameterIds::tapTime[tap]);
        raw.tapDivision[tap] = bind(ParameterIds::tapDivision[tap]);
        raw.tapPan[tap] = bind(ParameterIds::tapPan[tap]);
        raw.tapLevel[tap] = bind(ParameterIds::tapLevel[tap]);
        raw.tapEnabled[tap] = bind(ParameterIds::tapEnabled[tap]);
    }
    raw.feedback = bind(ParameterIds::feedback);
    raw.cross = bind(ParameterIds::cross);
    raw.spread = bind(ParameterIds::spread);
    raw.duck = bind(ParameterIds::duck);
    raw.duckAttack = bind(ParameterIds::duckAttack);
    raw.duckRelease = bind(ParameterIds::duckRelease);
    raw.diffusionAmount = bind(ParameterIds::diffusionAmount);
    raw.diffusionSize = bind(ParameterIds::diffusionSize);
    raw.modulationAmount = bind(ParameterIds::modulationAmount);
    raw.modulationRate = bind(ParameterIds::modulationRate);
    raw.pitchShift = bind(ParameterIds::pitchShift);
    raw.pitchDetune = bind(ParameterIds::pitchDetune);
    raw.ghostShift = bind(ParameterIds::ghostShift);
    raw.ghostDetune = bind(ParameterIds::ghostDetune);
    raw.phaserResonance = bind(ParameterIds::phaserResonance);
    raw.phaserStages = bind(ParameterIds::phaserStages);
    raw.pitchMix = bind(ParameterIds::pitchMix);
    raw.mix = bind(ParameterIds::mix);
    raw.lowCut = bind(ParameterIds::lowCut);
    raw.highCut = bind(ParameterIds::highCut);
    raw.output = bind(ParameterIds::output);
    raw.bypass = bind(ParameterIds::bypass);
    raw.freeze = bind(ParameterIds::freeze);
    raw.freezeToggle = bind(ParameterIds::freezeToggle);
    raw.freezeBuffer = bind(ParameterIds::freezeBuffer);
    raw.freezeTime = bind(ParameterIds::freezeTime);
    raw.freezeSync = bind(ParameterIds::freezeSync);
    raw.mode = bind(ParameterIds::mode);
    raw.distortionType = bind(ParameterIds::distortionType);
    raw.drive = bind(ParameterIds::drive);
    raw.age = bind(ParameterIds::age);
    raw.wow = bind(ParameterIds::wow);
    raw.flutter = bind(ParameterIds::flutter);
    raw.twinTapeSpeed1 = bind(ParameterIds::twinTapeSpeed1);
    raw.twinTapeSpeed2 = bind(ParameterIds::twinTapeSpeed2);
    raw.twinTapeAge1 = bind(ParameterIds::twinTapeAge1);
    raw.twinTapeShine1 = bind(ParameterIds::twinTapeShine1);
    raw.twinTapeAge2 = bind(ParameterIds::twinTapeAge2);
    raw.twinTapeShine2 = bind(ParameterIds::twinTapeShine2);
    raw.twinTapeGain1 = bind(ParameterIds::twinTapeGain1);
    raw.twinTapeGain2 = bind(ParameterIds::twinTapeGain2);
    raw.sequencerEnabled = bind("sequencerEnabled");
    raw.sequencerHostSync = bind("sequencerHostSync");
    raw.sequencerRate = bind("sequencerRate");
    raw.sequencerStart = bind("sequencerStart");
    raw.sequencerEnd = bind("sequencerEnd");
    raw.sequencerDirection = bind("sequencerDirection");
    raw.sequencerBipolar = bind("sequencerBipolar");
    raw.sequencerUnipolarNegative = bind("sequencerUnipolarNegative");
    raw.sequencerAttack = bind("sequencerAttack");
    raw.sequencerRelease = bind("sequencerRelease");
    raw.sequencerPeak = bind("sequencerPeak");
    raw.sequencerMove = bind("sequencerMove");
    raw.sequencerGateShortLength = bind("sequencerGateShortLength");
    raw.sequencerGateLongLength = bind("sequencerGateLongLength");
    raw.sequencerGateMode = bind("sequencerGateMode");
    for (int step = 0; step < afterglow::sequencer::stepCount; ++step)
    {
        const auto index = static_cast<size_t>(step);
        raw.sequencerSteps[index] = bind(
            afterglow::sequencer::stepParameterId(step).toRawUTF8());
        raw.sequencerGateSteps[index] = bind(
            afterglow::sequencer::gateStepParameterId(step).toRawUTF8());
    }
    for (int slot = 0; slot < afterglow::sequencer::targetSlotCount; ++slot)
    {
        const auto index = static_cast<size_t>(slot);
        raw.sequencerTargets[index] = bind(
            afterglow::sequencer::targetParameterId(slot).toRawUTF8());
        raw.sequencerTargetEnabled[index] = bind(
            afterglow::sequencer::targetEnabledParameterId(slot).toRawUTF8());
        raw.sequencerTargetDepth[index] = bind(
            afterglow::sequencer::targetDepthParameterId(slot).toRawUTF8());
    }
    for (size_t target = 0; target < afterglow::sequencer::targets.size();
         ++target)
        sequencerTargetParameters[target] = parameters.getParameter(
            afterglow::sequencer::targets[target].parameterId);
    sequencerTimeDivisionParameters[0]
        = parameters.getParameter(ParameterIds::divisionL);
    sequencerTimeDivisionParameters[1]
        = parameters.getParameter(ParameterIds::divisionR);
    for (size_t tap = 0; tap < multiTapCount; ++tap)
        sequencerTimeDivisionParameters[2 + tap]
            = parameters.getParameter(ParameterIds::tapDivision[tap]);
}

float AfterglowAudioProcessor::load(const std::atomic<float>* value) noexcept
{
    const float loaded = value != nullptr ? value->load(std::memory_order_relaxed) : 0.0f;
    return std::isfinite(loaded) ? loaded : 0.0f;
}

bool AfterglowAudioProcessor::isSequencerTargetAssigned(
    int targetChoice) const noexcept
{
    if (targetChoice <= 0)
        return false;
    for (size_t slot = 0; slot < raw.sequencerTargets.size(); ++slot)
        if (load(raw.sequencerTargetEnabled[slot]) >= 0.5f
            && static_cast<int>(std::lround(load(raw.sequencerTargets[slot])))
                   == targetChoice)
            return true;
    return false;
}

float AfterglowAudioProcessor::sequencerTargetDepth(
    int targetChoice) const noexcept
{
    if (targetChoice <= 0)
        return 1.0f;

    for (size_t slot = 0; slot < raw.sequencerTargets.size(); ++slot)
        if (load(raw.sequencerTargetEnabled[slot]) >= 0.5f
            && static_cast<int>(std::lround(load(raw.sequencerTargets[slot])))
                   == targetChoice)
            return juce::jlimit(0.0f, 1.0f,
                                load(raw.sequencerTargetDepth[slot]));

    return 1.0f;
}

float AfterglowAudioProcessor::sequencerModulatedValue(
    int targetChoice, float baseValue, float canonicalSequenceValue,
    bool bipolar, bool unipolarNegative,
    juce::RangedAudioParameter* valueParameter) const noexcept
{
    if (! isSequencerTargetAssigned(targetChoice)
        || targetChoice > static_cast<int>(sequencerTargetParameters.size()))
        return baseValue;

    auto* parameter = valueParameter != nullptr
        ? valueParameter
        : sequencerTargetParameters[static_cast<size_t>(targetChoice - 1)];
    if (parameter == nullptr)
        return baseValue;

    canonicalSequenceValue = afterglow::sequencer::applyTargetDepth(
        canonicalSequenceValue, bipolar,
        sequencerTargetDepth(targetChoice));
    const float baseNormalised = juce::jlimit(
        0.0f, 1.0f, parameter->convertTo0to1(baseValue));
    float modulatedNormalised = baseNormalised;
    if (bipolar)
    {
        // The saved knob value is the centre. Use equal headroom on both
        // sides so a sine remains symmetrical and never clips at one end.
        const float deviation = 2.0f * canonicalSequenceValue - 1.0f;
        const float radius = juce::jmin(baseNormalised,
                                        1.0f - baseNormalised);
        modulatedNormalised = baseNormalised + deviation * radius;
    }
    else
    {
        // Unipolar zero is the saved knob value.  The positive direction
        // moves toward the maximum; the negative direction uses the same
        // step shape and depth but moves toward the minimum.
        const float amount = juce::jlimit(
            0.0f, 1.0f, 2.0f * canonicalSequenceValue - 1.0f);
        modulatedNormalised = unipolarNegative
            ? baseNormalised - amount * baseNormalised
            : baseNormalised + amount * (1.0f - baseNormalised);
    }
    modulatedNormalised = juce::jlimit(0.0f, 1.0f, modulatedNormalised);
    sequencerAnimatedNormalised[static_cast<size_t>(targetChoice - 1)].store(
        modulatedNormalised, std::memory_order_relaxed);
    return parameter->convertFrom0to1(modulatedNormalised);
}

std::optional<float>
AfterglowAudioProcessor::getSequencerAnimatedNormalised(
    const juce::String& parameterId) const noexcept
{
    const int choice = afterglow::sequencer::targetChoiceForParameter(
        parameterId);
    if (choice <= 0
        || choice > static_cast<int>(sequencerAnimatedNormalised.size())
        || load(raw.bypass) >= 0.5f
        || lastCallbackWasBypassed.load(std::memory_order_relaxed)
        || load(raw.sequencerEnabled) < 0.5f
        || ! isSequencerTargetAssigned(choice))
        return std::nullopt;

    const auto lastCallback = lastProcessBlockMs.load(
        std::memory_order_relaxed);
    const auto now = juce::Time::getMillisecondCounter();
    if (lastCallback == 0 || now - lastCallback > 250u)
        return std::nullopt;

    const float value = sequencerAnimatedNormalised[
        static_cast<size_t>(choice - 1)].load(std::memory_order_relaxed);
    if (! std::isfinite(value) || value < 0.0f)
        return std::nullopt;
    return juce::jlimit(0.0f, 1.0f, value);
}

float AfterglowAudioProcessor::onePoleCoefficient(float cutoffHz, double sampleRate) noexcept
{
    const auto safeRate = juce::jmax(1.0, sampleRate);
    const auto safeCutoff = juce::jlimit(1.0f, static_cast<float>(safeRate * 0.45), cutoffHz);
    return std::exp(-juce::MathConstants<float>::twoPi * safeCutoff
                    / static_cast<float>(safeRate));
}

float AfterglowAudioProcessor::envelopeCoefficient(float timeMs, double sampleRate) noexcept
{
    const float safeTimeSeconds = juce::jmax(0.001f, timeMs * 0.001f);
    const float safeRate = static_cast<float>(juce::jmax(1.0, sampleRate));
    return std::exp(-1.0f / (safeTimeSeconds * safeRate));
}

float AfterglowAudioProcessor::applyInputDrive(float sample, float amount,
                                                int distortionType) noexcept
{
    const auto safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    if (safeAmount <= 0.0f)
        return sample;

    float saturated = sample;
    if (distortionType == 2)
    {
        const float driveGain = 1.0f + safeAmount * 9.0f;
        const float bias = 0.05f + safeAmount * 0.25f;
        const float zeroOffset = std::tanh(bias);
        const float reference = std::tanh(0.80f * driveGain + bias)
                              - zeroOffset;
        const float normaliser = juce::jmax(0.001f, reference);
        const float outputCompensation = 1.0f / (1.0f + 0.9f * safeAmount);
        saturated = (std::tanh(sample * driveGain + bias) - zeroOffset)
                  / normaliser * outputCompensation;
    }
    else if (distortionType == 1)
    {
        const float driveGain = 1.0f + safeAmount * 7.0f;
        const float normaliser = juce::jmax(
            0.001f, std::atan(driveGain));
        const float outputCompensation = 1.0f / (1.0f + 1.2f * safeAmount);
        saturated = std::atan(sample * driveGain)
                  / normaliser * outputCompensation;
    }
    else
    {
        const float driveGain = 1.0f + safeAmount * (maximumDriveGain - 1.0f);
        const float outputCompensation = 1.0f / (1.0f + 3.0f * safeAmount);
        saturated = std::tanh(sample * driveGain) * outputCompensation;
    }
    return sample + (saturated - sample) * safeAmount;
}

float AfterglowAudioProcessor::processRectifyDrive(float sample, float amount,
                                                    int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    const float driveGain = 1.0f + safeAmount * 11.0f;
    const float rectified = std::abs(std::tanh(sample * driveGain));
    const float dcBlocked = rectified - rectifyPreviousInput[index]
                          + rectifyDcCoefficient * rectifyPreviousOutput[index];
    rectifyPreviousInput[index] = rectified;
    rectifyPreviousOutput[index] = sanitiseSample(dcBlocked, 4.0f);

    const float outputCompensation = 0.78f / (1.0f + 0.65f * safeAmount);
    const float shaped = rectifyPreviousOutput[index] * outputCompensation;
    return sample + (shaped - sample) * safeAmount;
}

float AfterglowAudioProcessor::processCrackleDrive(float sample, float amount,
                                                   int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    const float activity = juce::jlimit(0.0f, 1.0f, std::abs(sample) * 2.5f);
    const float eventRateHz = 4.0f + safeAmount * safeAmount * 360.0f;
    const float eventProbability = eventRateHz
        / static_cast<float>(juce::jmax(1.0, currentSampleRate));
    const float trigger = nextNoiseSample(crackleNoiseState[index]) * 0.5f + 0.5f;
    if (trigger < eventProbability * (0.20f + activity * 0.80f))
    {
        const float polarity = nextNoiseSample(crackleNoiseState[index]);
        crackleBurst[index] = polarity * (0.025f + safeAmount * 0.32f)
                            * (0.30f + activity * 0.70f);
    }

    const float burstDurationSeconds = juce::jmap(safeAmount, 0.0035f, 0.00065f);
    const float burstDecay = juce::jlimit(
        0.0f, 0.999999f,
        1.0f - 1.0f
            / (burstDurationSeconds
                * static_cast<float>(juce::jmax(1.0, currentSampleRate))));
    const float burst = crackleBurst[index];
    crackleBurst[index] *= burstDecay;

    const float driveGain = 1.0f + safeAmount * 5.0f;
    const float normaliser = juce::jmax(0.001f, std::tanh(driveGain));
    const float rough = std::tanh(sample * driveGain) / normaliser + burst;
    const float dcBlocked = rough - cracklePreviousInput[index]
                          + crackleDcCoefficient * cracklePreviousOutput[index];
    cracklePreviousInput[index] = rough;
    cracklePreviousOutput[index] = sanitiseSample(dcBlocked, 4.0f);
    const float outputCompensation = 1.0f / (1.0f + safeAmount * 0.55f);
    const float shaped = cracklePreviousOutput[index] * outputCompensation;
    return sample + (shaped - sample) * safeAmount;
}

float AfterglowAudioProcessor::processLightningDrive(float sample, float amount,
                                                      int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    const float activity = juce::jlimit(0.0f, 1.0f, std::abs(sample) * 3.0f);
    const float whiteNoise = nextNoiseSample(lightningNoiseState[index])
                           * safeAmount * safeAmount * 0.075f
                           * (0.20f + activity * 0.80f);
    const float driveGain = 1.0f + safeAmount * 18.0f;
    const float driven = sample * driveGain;
    const float hardClipped = juce::jlimit(-1.0f, 1.0f, driven);
    const float sharp = juce::jlimit(
        -1.05f, 1.05f, hardClipped + whiteNoise);
    const float dcBlocked = sharp - lightningPreviousInput[index]
                          + lightningDcCoefficient
                            * lightningPreviousOutput[index];
    lightningPreviousInput[index] = sharp;
    lightningPreviousOutput[index] = sanitiseSample(dcBlocked, 4.0f);

    const float outputCompensation = 0.92f / (1.0f + safeAmount * 1.35f);
    const float shaped = lightningPreviousOutput[index] * outputCompensation;
    return sample + (shaped - sample) * safeAmount;
}

float AfterglowAudioProcessor::processAmpDrive(float sample, float amount,
                                               int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    const float preampGain = 1.0f + safeAmount * 13.0f;
    const float bias = 0.08f + safeAmount * 0.22f;
    const float zeroOffset = std::tanh(bias);
    const float reference = juce::jmax(
        0.001f, std::tanh(preampGain * 0.75f + bias) - zeroOffset);
    const float preamp = (std::tanh(sample * preampGain + bias) - zeroOffset)
                       / reference;
    const float powerGain = 1.0f + safeAmount * 3.5f;
    const float powerReference = juce::jmax(0.001f, std::tanh(powerGain));
    const float powerStage = std::tanh(preamp * powerGain) / powerReference;

    ampLowpassState[index] = (1.0f - ampToneCoefficient) * powerStage
                           + ampToneCoefficient * ampLowpassState[index];
    const float dcBlocked = ampLowpassState[index] - ampPreviousInput[index]
                          + ampDcCoefficient * ampPreviousOutput[index];
    ampPreviousInput[index] = ampLowpassState[index];
    ampPreviousOutput[index] = sanitiseSample(dcBlocked, 4.0f);

    const float outputCompensation = 0.92f / (1.0f + safeAmount * 0.35f);
    const float shaped = ampPreviousOutput[index] * outputCompensation;
    return sample + (shaped - sample) * safeAmount;
}

float AfterglowAudioProcessor::processBumpyDrive(float sample, float amount,
                                                 int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);

    bumpyToneState[index] = (1.0f - bumpyToneCoefficient) * sample
                          + bumpyToneCoefficient * bumpyToneState[index];
    const float midBand = sample - bumpyToneState[index];
    const float preEmphasised = sample + safeAmount
        * (0.72f * midBand - 0.10f * bumpyToneState[index]);
    const float driveGain = 1.0f + safeAmount * 12.0f;
    const float driven = preEmphasised * driveGain;
    const float base = std::tanh(driven);
    const float ripple = std::sin(driven * (2.7f + safeAmount * 2.3f)
                                  + 0.35f * std::sin(driven * 1.7f));
    const float rippleEnvelope = safeAmount * 0.16f
        * (1.0f - std::exp(-std::abs(driven) * 0.80f));
    const float asymmetric = base + ripple * rippleEnvelope
                           + safeAmount * 0.055f * base * base;
    const float dcBlocked = asymmetric - bumpyPreviousInput[index]
                          + bumpyDcCoefficient
                            * bumpyPreviousOutput[index];
    bumpyPreviousInput[index] = asymmetric;
    bumpyPreviousOutput[index] = sanitiseSample(dcBlocked, 4.0f);

    const float outputCompensation = 0.92f / (1.0f + safeAmount * 1.05f);
    const float shaped = bumpyPreviousOutput[index] * outputCompensation;
    return sample + (shaped - sample) * safeAmount;
}

float AfterglowAudioProcessor::processAsymmetricalDrive(
    float sample, float amount, int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    const float driveGain = 1.0f + safeAmount * 11.0f;
    const float bias = 0.035f + safeAmount * 0.20f;
    const float zeroOffset = std::tanh(bias);
    const float positiveScale = juce::jmax(
        0.001f,
        std::tanh(driveGain * (1.0f + safeAmount * 0.55f) + bias)
            - zeroOffset);
    const float negativeScale = juce::jmax(
        0.001f,
        zeroOffset
            - std::tanh(-driveGain * (0.72f + safeAmount * 0.18f) + bias));
    const float shaped = sample >= 0.0f
        ? (std::tanh(sample * driveGain * (1.0f + safeAmount * 0.55f)
                     + bias) - zeroOffset) / positiveScale
        : (std::tanh(sample * driveGain * (0.72f + safeAmount * 0.18f)
                     + bias) - zeroOffset) / negativeScale;
    const float dcBlocked = shaped - asymmetricalPreviousInput[index]
                          + asymmetricalDcCoefficient
                                * asymmetricalPreviousOutput[index];
    asymmetricalPreviousInput[index] = shaped;
    asymmetricalPreviousOutput[index] = sanitiseSample(dcBlocked, 4.0f);

    const float outputCompensation = 0.94f / (1.0f + safeAmount * 0.68f);
    const float output = asymmetricalPreviousOutput[index]
                       * outputCompensation;
    return sample + (output - sample) * safeAmount;
}

float AfterglowAudioProcessor::processRazorDrive(float sample, float amount,
                                                 int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    razorToneState[index] = (1.0f - razorToneCoefficient) * sample
                          + razorToneCoefficient * razorToneState[index];
    const float edge = sample - razorToneState[index];
    const float preEmphasised = sample
                              + edge * safeAmount * (1.2f + safeAmount * 2.4f);
    const float driveGain = 1.0f + safeAmount * 19.0f;
    const float driven = preEmphasised * driveGain;
    const float sharp = std::tanh(driven)
                      + std::sin(driven * (2.6f + safeAmount * 1.8f))
                            * safeAmount * 0.15f;
    const float dcBlocked = sharp - razorPreviousInput[index]
                          + razorDcCoefficient * razorPreviousOutput[index];
    razorPreviousInput[index] = sharp;
    razorPreviousOutput[index] = sanitiseSample(dcBlocked, 4.0f);

    const float outputCompensation = 0.88f / (1.0f + safeAmount * 1.10f);
    const float output = razorPreviousOutput[index] * outputCompensation;
    return sample + (output - sample) * safeAmount;
}

float AfterglowAudioProcessor::processPixelatedDrive(
    float sample, float amount, int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    const float holdRate = 1.0f - 0.94f * safeAmount * safeAmount;
    pixelatedPhase[index] += holdRate;
    if (pixelatedPhase[index] >= 1.0f)
    {
        pixelatedPhase[index] -= 1.0f;
        pixelatedHeldSample[index] = sample;
    }

    const int bitDepth = juce::jlimit(
        4, 16, juce::roundToInt(16.0f - safeAmount * 12.0f));
    const float quantisationLevels = static_cast<float>(
        (1u << static_cast<unsigned int>(bitDepth - 1)) - 1u);
    const float dither = nextNoiseSample(pixelatedNoiseState[index])
                       * safeAmount * 0.35f / quantisationLevels;
    const float quantised = std::round(
        (pixelatedHeldSample[index] + dither) * quantisationLevels)
        / quantisationLevels;
    const float output = sanitiseSample(
        quantised / (1.0f + safeAmount * 0.08f), 2.0f);
    return sample + (output - sample) * safeAmount;
}

float AfterglowAudioProcessor::processCombDrive(float sample, float amount,
                                                int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    const size_t delaySamples = static_cast<size_t>(juce::jlimit(
        2, static_cast<int>(distortionCombBufferSize - 1),
        juce::roundToInt(47.0f - safeAmount * 36.0f)
            + static_cast<int>(index) * 3));
    const size_t write = distortionCombWritePosition[index];
    const size_t read = (write + distortionCombBufferSize - delaySamples)
                      % distortionCombBufferSize;
    const float delayed = distortionCombBuffer[index][read];
    distortionCombDampingState[index] =
        (1.0f - distortionCombDampingCoefficient) * delayed
        + distortionCombDampingCoefficient
            * distortionCombDampingState[index];
    const float feedback = 0.15f + safeAmount * 0.70f;
    distortionCombBuffer[index][write] = std::tanh(
        sample + distortionCombDampingState[index] * feedback);
    distortionCombWritePosition[index] =
        (write + 1u) % distortionCombBufferSize;

    const float driveGain = 1.0f + safeAmount * 2.5f;
    const float resonant = sample
        + distortionCombDampingState[index] * (0.30f + safeAmount * 0.60f);
    const float normaliser = juce::jmax(0.001f, std::tanh(driveGain));
    const float shaped = std::tanh(resonant * driveGain) / normaliser;
    const float output = shaped / (1.0f + safeAmount * 0.38f);
    return sample + (output - sample) * safeAmount;
}

float AfterglowAudioProcessor::processStressedDrive(
    float sample, float amount, int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    const float driveGain = 1.0f + safeAmount * 21.0f;
    const float driven = sample * driveGain;
    const float compressed = std::tanh(driven);
    const float folded = std::sin(
        driven * (1.25f + safeAmount * 0.75f));
    const float stressed = compressed * (1.0f - safeAmount * 0.30f)
                         + folded * safeAmount * 0.30f
                         + compressed * compressed * safeAmount * 0.045f;
    const float dcBlocked = stressed - stressedPreviousInput[index]
                          + stressedDcCoefficient
                                * stressedPreviousOutput[index];
    stressedPreviousInput[index] = stressed;
    stressedPreviousOutput[index] = sanitiseSample(dcBlocked, 4.0f);

    const float outputCompensation = 0.90f / (1.0f + safeAmount * 1.12f);
    const float output = stressedPreviousOutput[index] * outputCompensation;
    return sample + (output - sample) * safeAmount;
}

float AfterglowAudioProcessor::processSamuraiDrive(
    float sample, float amount, int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    samuraiToneState[index] = (1.0f - samuraiToneCoefficient) * sample
                            + samuraiToneCoefficient
                                * samuraiToneState[index];
    const float edge = sample - samuraiToneState[index];
    const float driven = (sample + edge * safeAmount * 2.8f)
                       * (1.0f + safeAmount * 15.0f);
    const float deadZone = 0.035f + safeAmount * 0.10f;
    const float slicedMagnitude = juce::jmax(
        0.0f, std::abs(driven) - deadZone);
    const float sliced = std::copysign(slicedMagnitude, driven);
    const float blade = std::tanh(sliced * (2.8f + safeAmount * 5.5f))
                      + std::sin(driven * 4.6f) * safeAmount * 0.10f;
    const float dcBlocked = blade - samuraiPreviousInput[index]
                          + samuraiDcCoefficient
                                * samuraiPreviousOutput[index];
    samuraiPreviousInput[index] = blade;
    samuraiPreviousOutput[index] = sanitiseSample(dcBlocked, 4.0f);

    const float outputCompensation = 0.87f / (1.0f + safeAmount * 0.78f);
    const float output = samuraiPreviousOutput[index] * outputCompensation;
    return sample + (output - sample) * safeAmount;
}

float AfterglowAudioProcessor::processFreshDrive(float sample, float amount,
                                                 int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    freshToneState[index] = (1.0f - freshToneCoefficient) * sample
                          + freshToneCoefficient * freshToneState[index];
    const float highBand = sample - freshToneState[index];
    const float exciterGain = 2.0f + safeAmount * 10.0f;
    const float exciterNormaliser = juce::jmax(
        0.001f, std::tanh(exciterGain));
    const float excitedHigh = std::tanh(highBand * exciterGain)
                           / exciterNormaliser;
    const float brightened = sample
        + excitedHigh * safeAmount * (0.32f + safeAmount * 0.40f);
    const float outputDrive = 1.0f + safeAmount * 0.55f;
    const float outputNormaliser = juce::jmax(
        0.001f, std::tanh(outputDrive));
    const float output = std::tanh(brightened * outputDrive)
                       / outputNormaliser
                       / (1.0f + safeAmount * 0.12f);
    return sample + (sanitiseSample(output, 2.0f) - sample) * safeAmount;
}

float AfterglowAudioProcessor::processHardClipDrive(float sample,
                                                    float amount) noexcept
{
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    if (safeAmount <= 0.0f)
        return sample;

    const float inputGain = 1.0f + safeAmount * 19.0f;
    const float clipped = juce::jlimit(-1.0f, 1.0f, sample * inputGain);
    const float outputCompensation = 1.0f / (1.0f + safeAmount * 0.80f);
    const float shaped = clipped * outputCompensation;
    return sample + (shaped - sample) * safeAmount;
}

float AfterglowAudioProcessor::processFuzzDrive(float sample, float amount,
                                                int channel) noexcept
{
    const auto index = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeAmount = juce::jlimit(0.0f, 1.0f, amount);
    if (safeAmount <= 0.0f)
        return sample;

    // A deliberately compressed, asymmetric fuzz stage rather than another
    // generic clipper.  The unequal rails create even harmonics, the fixed
    // post-clip tone removes brittle square-wave fizz, and DC removal keeps
    // the bias from entering the delay input.
    const float inputGain = 3.0f + safeAmount * 47.0f;
    const float bias = 0.015f + safeAmount * 0.12f;
    const float positiveRail = 0.70f - safeAmount * 0.18f;
    const float negativeRail = -(0.50f - safeAmount * 0.10f);
    const float driven = sample * inputGain + bias;
    const float clipped = juce::jlimit(
        negativeRail, positiveRail, driven);
    const float zeroOffset = juce::jlimit(
        negativeRail, positiveRail, bias);
    const float asymmetric = (clipped - zeroOffset)
        / juce::jmax(0.001f, juce::jmax(positiveRail, -negativeRail));

    fuzzToneState[index] = (1.0f - fuzzToneCoefficient) * asymmetric
                         + fuzzToneCoefficient * fuzzToneState[index];
    const float dcBlocked = fuzzToneState[index] - fuzzPreviousInput[index]
                          + fuzzDcCoefficient * fuzzPreviousOutput[index];
    fuzzPreviousInput[index] = fuzzToneState[index];
    fuzzPreviousOutput[index] = sanitiseSample(dcBlocked, 4.0f);

    const float outputCompensation = 0.78f
        / (1.0f + safeAmount * 0.30f);
    const float shaped = fuzzPreviousOutput[index] * outputCompensation;
    return sample + (shaped - sample) * safeAmount;
}

float AfterglowAudioProcessor::processDistortionType(
    float sample, float amount, int channel, int distortionType) noexcept
{
    // Several stateful distortion models still perform filters, noise and
    // nonlinear functions when their wet amount is exactly zero.  Their
    // output is the untouched sample in that state, so avoid dispatching the
    // inactive model altogether.  The smoothed Drive value still exercises
    // the full path as soon as it moves above zero.
    if (amount <= 0.0f)
        return sample;

    switch (juce::jlimit(0, distortionTypeCount - 1, distortionType))
    {
        case 0:  return applyInputDrive(sample, amount, 0);
        case 1:  return applyInputDrive(sample, amount, 1);
        case 2:  return applyInputDrive(sample, amount, 2);
        case 3:  return processRectifyDrive(sample, amount, channel);
        case 4:  return processCrackleDrive(sample, amount, channel);
        case 5:  return processLightningDrive(sample, amount, channel);
        case 6:  return processAmpDrive(sample, amount, channel);
        case 7:  return processBumpyDrive(sample, amount, channel);
        case 8:  return processAsymmetricalDrive(sample, amount, channel);
        case 9:  return processRazorDrive(sample, amount, channel);
        case 10: return processPixelatedDrive(sample, amount, channel);
        case 11: return processCombDrive(sample, amount, channel);
        case 12: return processStressedDrive(sample, amount, channel);
        case 13: return processSamuraiDrive(sample, amount, channel);
        case 14: return processFreshDrive(sample, amount, channel);
        case 15: return processHardClipDrive(sample, amount);
        case 16: return processFuzzDrive(sample, amount, channel);
        default: break;
    }

    return sample;
}

void AfterglowAudioProcessor::resetDistortionState() noexcept
{
    rectifyPreviousInput.fill(0.0f);
    rectifyPreviousOutput.fill(0.0f);
    crackleBurst.fill(0.0f);
    cracklePreviousInput.fill(0.0f);
    cracklePreviousOutput.fill(0.0f);
    crackleNoiseState = { 0xa511e9b3u, 0x63d83595u };
    lightningPreviousInput.fill(0.0f);
    lightningPreviousOutput.fill(0.0f);
    lightningNoiseState = { 0x27d4eb2du, 0x165667b1u };
    ampLowpassState.fill(0.0f);
    ampPreviousInput.fill(0.0f);
    ampPreviousOutput.fill(0.0f);
    bumpyToneState.fill(0.0f);
    bumpyPreviousInput.fill(0.0f);
    bumpyPreviousOutput.fill(0.0f);
    asymmetricalPreviousInput.fill(0.0f);
    asymmetricalPreviousOutput.fill(0.0f);
    razorToneState.fill(0.0f);
    razorPreviousInput.fill(0.0f);
    razorPreviousOutput.fill(0.0f);
    pixelatedHeldSample.fill(0.0f);
    pixelatedPhase.fill(1.0f);
    pixelatedNoiseState = { 0x94d049bbu, 0x369dea0fu };
    distortionCombBuffer = {};
    distortionCombWritePosition.fill(0u);
    distortionCombDampingState.fill(0.0f);
    stressedPreviousInput.fill(0.0f);
    stressedPreviousOutput.fill(0.0f);
    samuraiToneState.fill(0.0f);
    samuraiPreviousInput.fill(0.0f);
    samuraiPreviousOutput.fill(0.0f);
    freshToneState.fill(0.0f);
    fuzzToneState.fill(0.0f);
    fuzzPreviousInput.fill(0.0f);
    fuzzPreviousOutput.fill(0.0f);
}

float AfterglowAudioProcessor::applyFeedbackSaturation(float sample, float headroom) noexcept
{
    const auto safeHeadroom = juce::jmax(0.001f, headroom);
    return safeHeadroom * std::tanh(sample / safeHeadroom);
}

void AfterglowAudioProcessor::applyOutputSafety(float& left,
                                                 float& right) noexcept
{
    // Protect only genuinely excessive wet output.  The curve is exactly
    // unity below -2 dBFS, has no envelope or time constants, and approaches
    // a -0.5 dBFS sample ceiling.  One shared gain preserves the stereo image
    // instead of making each channel compress independently.  MIX and OUT
    // remain after this stage, so the user can still raise the result
    // deliberately.
    constexpr float knee = 0.7943282f;
    constexpr float ceiling = 0.9440609f;
    const float magnitude = juce::jmax(std::abs(left), std::abs(right));
    if (magnitude <= knee)
        return;

    const float range = ceiling - knee;
    const float limited = knee + range * std::tanh((magnitude - knee) / range);
    const float gain = limited / magnitude;
    left *= gain;
    right *= gain;
}

float AfterglowAudioProcessor::sanitiseSample(float sample, float limit) noexcept
{
    if (! std::isfinite(sample))
        return 0.0f;

    return juce::jlimit(-limit, limit, sample);
}

bool AfterglowAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto input = layouts.getMainInputChannelSet();
    const auto output = layouts.getMainOutputChannelSet();
    const bool supportedOutput = output == juce::AudioChannelSet::mono()
                              || output == juce::AudioChannelSet::stereo();
    return supportedOutput && input == output;
}

void AfterglowAudioProcessor::initialiseSmoother(LinearSmoother& smoother, float value)
{
    smoother.reset(currentSampleRate, smoothingSeconds);
    smoother.setCurrentAndTargetValue(value);
}

void AfterglowAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);

    currentSampleRate = juce::jmax(1.0, sampleRate);
    rectifyDcCoefficient = onePoleCoefficient(18.0f, currentSampleRate);
    crackleDcCoefficient = onePoleCoefficient(22.0f, currentSampleRate);
    lightningDcCoefficient = onePoleCoefficient(28.0f, currentSampleRate);
    ampDcCoefficient = onePoleCoefficient(24.0f, currentSampleRate);
    ampToneCoefficient = onePoleCoefficient(9000.0f, currentSampleRate);
    bumpyDcCoefficient = onePoleCoefficient(22.0f, currentSampleRate);
    bumpyToneCoefficient = onePoleCoefficient(1450.0f, currentSampleRate);
    asymmetricalDcCoefficient = onePoleCoefficient(22.0f, currentSampleRate);
    razorToneCoefficient = onePoleCoefficient(2100.0f, currentSampleRate);
    razorDcCoefficient = onePoleCoefficient(26.0f, currentSampleRate);
    distortionCombDampingCoefficient = onePoleCoefficient(
        7600.0f, currentSampleRate);
    stressedDcCoefficient = onePoleCoefficient(26.0f, currentSampleRate);
    samuraiToneCoefficient = onePoleCoefficient(2700.0f, currentSampleRate);
    samuraiDcCoefficient = onePoleCoefficient(28.0f, currentSampleRate);
    freshToneCoefficient = onePoleCoefficient(3400.0f, currentSampleRate);
    fuzzDcCoefficient = onePoleCoefficient(18.0f, currentSampleRate);
    fuzzToneCoefficient = onePoleCoefficient(5200.0f, currentSampleRate);
    const auto delayBufferLength = static_cast<int>(std::ceil(currentSampleRate * maximumDelaySeconds)) + 8;
    delayBuffer.setSize(delayChannelCount, delayBufferLength, false, true, false);
    delayBuffer.clear();
    writePosition = 0;

    for (int stage = 0; stage < diffusionStageCount; ++stage)
    {
        const auto stageIndex = static_cast<size_t>(stage);
        const float maximumStageFraction = juce::jmax(
            diffusionStageFractions[0][stageIndex],
            diffusionStageFractions[1][stageIndex]);
        const auto stageBufferLength = static_cast<int>(std::ceil(
            currentSampleRate
                * (maximumDiffusionSeconds * maximumStageFraction
                   + maximumDiffusionModulationSeconds))) + 8;
        diffusionStageBuffer[stageIndex].setSize(
            delayChannelCount * diffusionBankCount,
            stageBufferLength, false, true, false);
        diffusionStageBuffer[stageIndex].clear();
        diffusionWritePosition[stageIndex] = 0;
    }

    wetFreeze.prepare(currentSampleRate);
    freezeDuration.reset();
    previousFreezeRequest = false;
    freezeExpiredGeneration.store(0, std::memory_order_release);
    sequencerFreePhase = 0.0;
    sequencerOnceRunning = false;
    sequencerHeldNotes = 0;
    sequencerPhraseTriggered = false;
    previousSequencerCanonical = 1.0f;
    sequencerGateGain = 1.0f;
    activeSequencerStep.store(-1, std::memory_order_relaxed);

    const float maximumDelaySamples = static_cast<float>(delayBufferLength - 4);
    const std::array<float, delayChannelCount> initialDelay
    {
        juce::jlimit(1.0f, maximumDelaySamples,
                     load(raw.timeL) * static_cast<float>(currentSampleRate / 1000.0)),
        juce::jlimit(1.0f, maximumDelaySamples,
                     load(raw.timeR) * static_cast<float>(currentSampleRate / 1000.0))
    };

    for (int channel = 0; channel < delayChannelCount; ++channel)
    {
        auto& state = digitalDelay[static_cast<size_t>(channel)];
        state.previousDelaySamples = initialDelay[static_cast<size_t>(channel)];
        state.targetDelaySamples = initialDelay[static_cast<size_t>(channel)];
        state.requestedDelaySamples = initialDelay[static_cast<size_t>(channel)];
        state.crossfade = 1.0f;
    }

    digitalCrossfadeStep = 1.0f / juce::jmax(1.0f, static_cast<float>(currentSampleRate * smoothingSeconds));

    tapeDelayL.reset(currentSampleRate, tapeTimeSmoothingSeconds);
    tapeDelayR.reset(currentSampleRate, tapeTimeSmoothingSeconds);
    tapeDelayL.setCurrentAndTargetValue(initialDelay[0]);
    tapeDelayR.setCurrentAndTargetValue(initialDelay[1]);

    const bool initialMultiTapSync = load(raw.multiTapSync) > 0.5f;
    initialiseSmoother(multiTapBlend,
                       load(raw.multiTap) > 0.5f ? 1.0f : 0.0f);
    for (size_t tap = 0; tap < multiTapCount; ++tap)
    {
        float tapMs = load(raw.tapTime[tap]);
        if (initialMultiTapSync)
        {
            const int division = juce::jlimit(
                0, static_cast<int>(tempoDivisionBeats.size()) - 1,
                static_cast<int>(std::lround(load(raw.tapDivision[tap]))));
            tapMs = 500.0f
                  * tempoDivisionBeats[static_cast<size_t>(division)];
        }
        multiTapDelayValue[tap].reset(
            currentSampleRate, tapeTimeSmoothingSeconds);
        multiTapDelayValue[tap].setCurrentAndTargetValue(juce::jlimit(
            1.0f, maximumDelaySamples,
            tapMs * static_cast<float>(currentSampleRate * 0.001)));
        initialiseSmoother(multiTapPanValue[tap], juce::jlimit(
            -1.0f, 1.0f, load(raw.tapPan[tap]) * 0.01f));
        initialiseSmoother(multiTapLevelValue[tap], juce::jlimit(
            0.0f, 1.0f, load(raw.tapLevel[tap]) * 0.01f));
        initialiseSmoother(multiTapEnabledValue[tap],
            load(raw.tapEnabled[tap]) > 0.5f ? 1.0f : 0.0f);
    }
    initialiseSmoother(multiTapLowpassCoefficientValue,
                       onePoleCoefficient(20000.0f, currentSampleRate));
    initialiseSmoother(multiTapHighpassCoefficientValue,
                       onePoleCoefficient(20.0f, currentSampleRate));
    initialiseSmoother(multiTapHeadroomValue, 8.0f);

    const int selectedMode = juce::jlimit(0, delayModeCount - 1,
        static_cast<int>(std::lround(load(raw.mode))));
    currentMode = selectedMode;
    digitalModeBlend.reset(currentSampleRate, smoothingSeconds);
    tapeModeBlend.reset(currentSampleRate, smoothingSeconds);
    bbdModeBlend.reset(currentSampleRate, smoothingSeconds);
    hifiModeBlend.reset(currentSampleRate, smoothingSeconds);
    ghostModeBlend.reset(currentSampleRate, smoothingSeconds);
    pitchModeBlend.reset(currentSampleRate, smoothingSeconds);
    reversePitchModeBlend.reset(currentSampleRate, smoothingSeconds);
    lofiModeBlend.reset(currentSampleRate, smoothingSeconds);
    crystalModeBlend.reset(currentSampleRate, smoothingSeconds);
    phaserModeBlend.reset(currentSampleRate, smoothingSeconds);
    lushPitchModeBlend.reset(currentSampleRate, smoothingSeconds);
    chromeTapeModeBlend.reset(currentSampleRate, smoothingSeconds);
    analogModeBlend.reset(currentSampleRate, smoothingSeconds);
    chaosModeBlend.reset(currentSampleRate, smoothingSeconds);
    pureReverseModeBlend.reset(currentSampleRate, smoothingSeconds);
    reverseChaosModeBlend.reset(currentSampleRate, smoothingSeconds);
    reverseForwardModeBlend.reset(currentSampleRate, smoothingSeconds);
    tapeIIModeBlend.reset(currentSampleRate, smoothingSeconds);
    colourModeBlend.reset(currentSampleRate, smoothingSeconds);
    twinTapeModeBlend.reset(currentSampleRate, smoothingSeconds);
    grainModeBlend.reset(currentSampleRate, smoothingSeconds);
    digitalModeBlend.setCurrentAndTargetValue(selectedMode == 0 ? 1.0f : 0.0f);
    tapeModeBlend.setCurrentAndTargetValue(selectedMode == 1 ? 1.0f : 0.0f);
    bbdModeBlend.setCurrentAndTargetValue(selectedMode == 2 ? 1.0f : 0.0f);
    hifiModeBlend.setCurrentAndTargetValue(selectedMode == 3 ? 1.0f : 0.0f);
    ghostModeBlend.setCurrentAndTargetValue(selectedMode == 4 ? 1.0f : 0.0f);
    pitchModeBlend.setCurrentAndTargetValue(selectedMode == 5 ? 1.0f : 0.0f);
    reversePitchModeBlend.setCurrentAndTargetValue(selectedMode == 6 ? 1.0f : 0.0f);
    lofiModeBlend.setCurrentAndTargetValue(selectedMode == 7 ? 1.0f : 0.0f);
    crystalModeBlend.setCurrentAndTargetValue(selectedMode == 8 ? 1.0f : 0.0f);
    phaserModeBlend.setCurrentAndTargetValue(selectedMode == 9 ? 1.0f : 0.0f);
    lushPitchModeBlend.setCurrentAndTargetValue(selectedMode == 10 ? 1.0f : 0.0f);
    chromeTapeModeBlend.setCurrentAndTargetValue(selectedMode == 11 ? 1.0f : 0.0f);
    analogModeBlend.setCurrentAndTargetValue(selectedMode == 12 ? 1.0f : 0.0f);
    chaosModeBlend.setCurrentAndTargetValue(selectedMode == ModeIndex::chaos ? 1.0f : 0.0f);
    pureReverseModeBlend.setCurrentAndTargetValue(selectedMode == ModeIndex::pureReverse ? 1.0f : 0.0f);
    reverseChaosModeBlend.setCurrentAndTargetValue(selectedMode == ModeIndex::reverseChaos ? 1.0f : 0.0f);
    reverseForwardModeBlend.setCurrentAndTargetValue(selectedMode == ModeIndex::reverseForward ? 1.0f : 0.0f);
    tapeIIModeBlend.setCurrentAndTargetValue(selectedMode == ModeIndex::tapeII ? 1.0f : 0.0f);
    colourModeBlend.setCurrentAndTargetValue(selectedMode == ModeIndex::colour ? 1.0f : 0.0f);
    twinTapeModeBlend.setCurrentAndTargetValue(
        selectedMode == ModeIndex::twinTape ? 1.0f : 0.0f);
    grainModeBlend.setCurrentAndTargetValue(
        selectedMode == ModeIndex::grain ? 1.0f : 0.0f);

    initialiseSmoother(feedbackValue, feedbackGainForPercentage(load(raw.feedback)));
    initialiseSmoother(echoOffsetValue, juce::jlimit(
        0.0f, 1.0f, load(raw.echoOffset) * 0.01f));
    initialiseSmoother(crossValue, juce::jlimit(0.0f, 1.0f, load(raw.cross) * 0.01f));
    initialiseSmoother(pingPongValue, load(raw.pingPong) > 0.5f ? 1.0f : 0.0f);
    initialiseSmoother(ratioStyleValue,
                       static_cast<int>(std::lround(load(raw.delayStyle)))
                               == DelayStyleIndex::ratio
                           ? 1.0f : 0.0f);
    initialiseSmoother(spreadValue, juce::jlimit(-1.0f, 1.0f, load(raw.spread) * 0.01f));
    initialiseSmoother(duckAmountValue, juce::jlimit(0.0f, 1.0f, load(raw.duck) * 0.01f));
    initialiseSmoother(duckAttackCoefficientValue,
                       envelopeCoefficient(load(raw.duckAttack), currentSampleRate));
    initialiseSmoother(duckReleaseCoefficientValue,
                       envelopeCoefficient(load(raw.duckRelease), currentSampleRate));
    initialiseSmoother(diffusionAmountValue,
                       juce::jlimit(0.0f, 1.0f, load(raw.diffusionAmount) * 0.01f));
    initialiseSmoother(diffusionSizeValue,
                       juce::jlimit(0.0f, 1.0f, load(raw.diffusionSize) * 0.01f));
    const float modulationAmount = juce::jlimit(
        0.0f, 1.0f, load(raw.modulationAmount) * 0.01f);
    initialiseSmoother(modulationAmountValue,
                       modulationAmount * modulationAmount
                           * static_cast<float>(currentSampleRate
                                               * maximumModulationDelaySeconds));
    initialiseSmoother(modulationRateValue,
                       juce::jlimit(0.02f, 10.0f, load(raw.modulationRate)));
    initialiseSmoother(mixValue, juce::jlimit(0.0f, 1.0f, load(raw.mix) * 0.01f));
    initialiseSmoother(outputGainValue, juce::Decibels::decibelsToGain(load(raw.output)));
    initialiseSmoother(bypassValue, load(raw.bypass) > 0.5f ? 1.0f : 0.0f);
    initialiseSmoother(driveValue, juce::jlimit(0.0f, 1.0f, load(raw.drive) * 0.01f));
    currentDistortionType = juce::jlimit(
        0, distortionTypeCount - 1,
        static_cast<int>(std::lround(load(raw.distortionType))));
    previousDistortionType = currentDistortionType;
    initialiseSmoother(distortionTypeCrossfade, 1.0f);
    initialiseSmoother(phaserResonanceValue,
                       juce::jlimit(0.0f, 1.0f,
                                    load(raw.phaserResonance) * 0.01f));
    initialiseSmoother(phaserStageValue,
                       juce::jlimit(2.0f, 12.0f,
                                    load(raw.phaserStages)));
    initialiseSmoother(pitchMixValue,
                       juce::jlimit(0.0f, 1.0f,
                                    load(raw.pitchMix) * 0.01f));

    const auto wow = juce::jlimit(0.0f, 1.0f, load(raw.wow) * 0.01f);
    const auto flutter = juce::jlimit(0.0f, 1.0f, load(raw.flutter) * 0.01f);
    initialiseSmoother(wowDepthValue, wow * wow * static_cast<float>(currentSampleRate * 0.010));
    initialiseSmoother(flutterDepthValue, flutter * flutter * static_cast<float>(currentSampleRate * 0.0015));

    const auto lowCut = load(raw.lowCut);
    const auto highCut = load(raw.highCut);
    const auto age = juce::jlimit(0.0f, 1.0f, load(raw.age) * 0.01f);
    const float averageDelayMs = (initialDelay[0] + initialDelay[1])
                               * 500.0f / static_cast<float>(currentSampleRate);
    const float tapeDelayWear = std::sqrt(juce::jlimit(0.0f, 1.0f,
                                                       averageDelayMs / 2000.0f));
    const float tapeWear = juce::jlimit(0.0f, 1.0f, age * 0.80f + tapeDelayWear * 0.20f);
    const auto tapeLowpassHz = juce::jmap(tapeWear, 12500.0f, 3200.0f);
    const auto tapeHighpassHz = juce::jmap(age, 35.0f, 180.0f);
    const float tapeIIWear = juce::jlimit(
        0.0f, 1.0f, age * 0.72f + tapeDelayWear * 0.18f);
    const auto tapeIILowpassHz = juce::jmap(
        tapeIIWear, 15500.0f, 3600.0f);
    const auto tapeIIHighpassHz = juce::jmap(age, 25.0f, 145.0f);
    const float colourWear = age * age * (3.0f - 2.0f * age);
    const auto colourLowpassHz = juce::jmap(
        colourWear, 20000.0f, 6200.0f);
    const auto colourHighpassHz = juce::jmap(
        colourWear, 10.0f, 90.0f);
    const float chromeTapeWear = juce::jlimit(
        0.0f, 1.0f, age * 0.90f + tapeDelayWear * 0.10f);
    const auto chromeTapeLowpassHz = juce::jmap(
        chromeTapeWear, 19000.0f, 3800.0f);
    const auto chromeTapeHighpassHz = juce::jmap(age, 20.0f, 160.0f);
    const auto hifiLowpassHz = juce::jmap(age, 19500.0f, 11500.0f);
    const auto hifiHighpassHz = juce::jmap(age, 18.0f, 65.0f);
    const auto ghostLowpassHz = juce::jmap(age, 17000.0f, 8500.0f);
    const auto ghostHighpassHz = juce::jmap(age, 25.0f, 120.0f);
    const float lofiWear = 0.30f + age * 0.70f;
    const auto lofiLowpassHz = juce::jmap(lofiWear, 9000.0f, 2400.0f);
    const auto lofiHighpassHz = juce::jmap(lofiWear, 45.0f, 170.0f);
    const auto crystalAgeLowpassHz = juce::jmap(age * age, 20000.0f, 4200.0f);
    initialiseSmoother(lowpassCoefficientValue, onePoleCoefficient(highCut, currentSampleRate));
    initialiseSmoother(highpassCoefficientValue, onePoleCoefficient(lowCut, currentSampleRate));
    initialiseSmoother(tapeLowpassCoefficientValue, onePoleCoefficient(tapeLowpassHz, currentSampleRate));
    initialiseSmoother(tapeHighpassCoefficientValue, onePoleCoefficient(tapeHighpassHz, currentSampleRate));
    initialiseSmoother(tapeIILowpassCoefficientValue,
                       onePoleCoefficient(tapeIILowpassHz, currentSampleRate));
    initialiseSmoother(tapeIIHighpassCoefficientValue,
                       onePoleCoefficient(tapeIIHighpassHz, currentSampleRate));
    initialiseSmoother(colourLowpassCoefficientValue,
                       onePoleCoefficient(colourLowpassHz, currentSampleRate));
    initialiseSmoother(colourHighpassCoefficientValue,
                       onePoleCoefficient(colourHighpassHz, currentSampleRate));
    initialiseSmoother(chromeTapeLowpassCoefficientValue,
                       onePoleCoefficient(chromeTapeLowpassHz, currentSampleRate));
    initialiseSmoother(chromeTapeHighpassCoefficientValue,
                       onePoleCoefficient(chromeTapeHighpassHz, currentSampleRate));
    initialiseSmoother(hifiLowpassCoefficientValue, onePoleCoefficient(hifiLowpassHz, currentSampleRate));
    initialiseSmoother(hifiHighpassCoefficientValue, onePoleCoefficient(hifiHighpassHz, currentSampleRate));
    initialiseSmoother(ghostLowpassCoefficientValue, onePoleCoefficient(ghostLowpassHz, currentSampleRate));
    initialiseSmoother(ghostHighpassCoefficientValue, onePoleCoefficient(ghostHighpassHz, currentSampleRate));
    initialiseSmoother(lofiLowpassCoefficientValue, onePoleCoefficient(lofiLowpassHz, currentSampleRate));
    initialiseSmoother(lofiHighpassCoefficientValue, onePoleCoefficient(lofiHighpassHz, currentSampleRate));
    initialiseSmoother(crystalAgeLowpassCoefficientValue,
                       onePoleCoefficient(crystalAgeLowpassHz, currentSampleRate));
    initialiseSmoother(ageValue, age);

    const std::array<float, delayChannelCount> initialTwinSpeedCodes
    {
        load(raw.twinTapeSpeed1), load(raw.twinTapeSpeed2)
    };
    const std::array<float, delayChannelCount> initialTwinAges
    {
        load(raw.twinTapeAge1) * 0.01f,
        load(raw.twinTapeAge2) * 0.01f
    };
    const std::array<float, delayChannelCount> initialTwinShines
    {
        load(raw.twinTapeShine1) * 0.01f,
        load(raw.twinTapeShine2) * 0.01f
    };
    const std::array<float, delayChannelCount> initialTwinGains
    {
        load(raw.twinTapeGain1), load(raw.twinTapeGain2)
    };
    for (int head = 0; head < delayChannelCount; ++head)
    {
        const auto index = static_cast<size_t>(head);
        const int speedCode = juce::jlimit(
            0, 5, static_cast<int>(std::lround(initialTwinSpeedCodes[index])));
        const float ratio = speedCode == 0 || speedCode == 5 ? 2.0f
                          : speedCode == 2 || speedCode == 3 ? 0.5f
                          : 1.0f;
        initialiseSmoother(twinTapeSpeedValue[index], ratio);
        initialiseSmoother(twinTapeReverseValue[index],
                           speedCode <= 2 ? 1.0f : 0.0f);
        initialiseSmoother(twinTapeAgeValue[index], juce::jlimit(
            0.0f, 1.0f, initialTwinAges[index]));
        const float shine = juce::jlimit(
            0.0f, 1.0f, initialTwinShines[index]);
        initialiseSmoother(twinTapeShineCoefficientValue[index],
            onePoleCoefficient(juce::jmap(shine * shine, 1800.0f, 20000.0f),
                               currentSampleRate));
        initialiseSmoother(twinTapeGainValue[index],
            juce::Decibels::decibelsToGain(initialTwinGains[index]));
    }

    for (int channel = 0; channel < delayChannelCount; ++channel)
    {
        const auto index = static_cast<size_t>(channel);
        const float delayMs = initialDelay[index] * 1000.0f / static_cast<float>(currentSampleRate);
        const float delayWear = std::sqrt(juce::jlimit(0.0f, 1.0f, delayMs / 2000.0f));
        const float bbdWear = juce::jlimit(0.0f, 1.0f,
                                           0.18f + age * 0.62f + delayWear * 0.20f);
        const float bbdLowpassHz = juce::jmap(bbdWear, 11000.0f, 2200.0f);
        const float bbdHighpassHz = juce::jmap(age, 35.0f, 180.0f);
        const float analogWear = juce::jlimit(
            0.0f, 1.0f, 0.08f + age * 0.55f + delayWear * 0.15f);
        const float analogLowpassHz = juce::jmap(
            analogWear, 19000.0f, 4400.0f);
        const float analogHighpassHz = juce::jmap(age, 25.0f, 120.0f);
        initialiseSmoother(bbdLowpassCoefficientValue[index],
                           onePoleCoefficient(bbdLowpassHz, currentSampleRate));
        initialiseSmoother(bbdHighpassCoefficientValue[index],
                           onePoleCoefficient(bbdHighpassHz, currentSampleRate));
        initialiseSmoother(analogLowpassCoefficientValue[index],
                           onePoleCoefficient(analogLowpassHz, currentSampleRate));
        initialiseSmoother(analogHighpassCoefficientValue[index],
                           onePoleCoefficient(analogHighpassHz, currentSampleRate));
    }

    lowpassState.fill(0.0f);
    highpassState.fill(0.0f);
    highpassInput.fill(0.0f);
    tapeLowpassState.fill(0.0f);
    tapeLowpassState2.fill(0.0f);
    tapeHighpassState.fill(0.0f);
    tapeHighpassInput.fill(0.0f);
    resetTapeIIState();
    resetColourState();
    resetTwinTapeState();
    chromeTapeLowpassState.fill(0.0f);
    chromeTapeLowpassState2.fill(0.0f);
    chromeTapeHighpassState.fill(0.0f);
    chromeTapeHighpassInput.fill(0.0f);
    bbdLowpassState.fill(0.0f);
    bbdLowpassState2.fill(0.0f);
    bbdHighpassState.fill(0.0f);
    bbdHighpassInput.fill(0.0f);
    analogLowpassState.fill(0.0f);
    analogLowpassState2.fill(0.0f);
    analogHighpassState.fill(0.0f);
    analogHighpassInput.fill(0.0f);
    hifiLowpassState.fill(0.0f);
    hifiHighpassState.fill(0.0f);
    hifiHighpassInput.fill(0.0f);
    resetGhostState();
    resetLoFiState();
    digitalTriangleState.fill(0.0f);
    multiTapDigitalTriangleState = {};
    resetCrystalState();
    resetPhaserState();
    resetGranularModeState();
    resetDistortionState();
    multiTapLowpassState.fill(0.0f);
    multiTapLowpassState2.fill(0.0f);
    multiTapHighpassState.fill(0.0f);
    multiTapHighpassInput.fill(0.0f);
    bbdNoiseState = { 0x9e3779b9u, 0x243f6a88u };
    analogNoiseState = { 0xd3a2646cu, 0xfd7046c5u };
    hifiNoiseState = { 0xb7e15162u, 0x8aed2a6bu };
    wowPhase = 0.0;
    flutterPhase = 0.0;
    modulationPhase = 0.0;
    crystalPhase = 0.0;
    diffusionPhaseA = 0.0;
    diffusionPhaseB = 0.37;
    pitchPhase = { 0.0f, 0.0f };
    reversePitchPhase = { 0.0f, 0.0f };
    lushPitchShiftPhase = { 0.0f, 0.0f };
    lushPitchDetunePhase = { 0.25f, 0.75f };
    lushPitchShimmerPhase = { 0.50f, 0.00f };
    multiTapPitchPhase = {};
    multiTapReversePitchPhase = {};
    multiTapLushShiftPhase = {};
    multiTapLushShimmerPhase = {{
        { 0.50f, 0.00f }, { 0.50f, 0.00f },
        { 0.50f, 0.00f }, { 0.50f, 0.00f }
    }};
    multiTapLushDetunePhase = {{
        { 0.25f, 0.75f }, { 0.25f, 0.75f },
        { 0.25f, 0.75f }, { 0.25f, 0.75f }
    }};
    multiTapNoiseState =
    {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au
    };
    pitchWindowSamples = juce::jlimit(
        64.0f, static_cast<float>(juce::jmax(64, delayBufferLength - 4)),
        static_cast<float>(currentSampleRate) * pitchWindowSeconds);
    const float initialPitchShift = juce::jlimit(
        -maximumPitchShiftSemitones, maximumPitchShiftSemitones,
        load(raw.pitchShift));
    const float initialPitchDetune = juce::jlimit(
        -maximumPitchDetuneSemitones, maximumPitchDetuneSemitones,
        load(raw.pitchDetune));
    initialiseSmoother(pitchRatioL, pitchRatioForSemitones(
        initialPitchShift - 0.5f * initialPitchDetune));
    initialiseSmoother(pitchRatioR, pitchRatioForSemitones(
        initialPitchShift + 0.5f * initialPitchDetune));
    initialiseSmoother(detuneRatioL, pitchRatioForSemitones(
        -0.5f * initialPitchDetune));
    initialiseSmoother(detuneRatioR, pitchRatioForSemitones(
        0.5f * initialPitchDetune));
    updateGhostOscillatorIncrements(load(raw.ghostShift),
                                    load(raw.ghostDetune));
    duckEnvelope = 0.0f;
}

void AfterglowAudioProcessor::releaseResources()
{
    delayBuffer.setSize(0, 0);
    for (auto& stageBuffer : diffusionStageBuffer)
        stageBuffer.setSize(0, 0);
    wetFreeze.reset();
    freezeDuration.reset();
    writePosition = 0;
    diffusionWritePosition.fill(0);
    previousFreezeRequest = false;
    pitchPhase = { 0.0f, 0.0f };
    reversePitchPhase = { 0.0f, 0.0f };
    lushPitchShiftPhase = { 0.0f, 0.0f };
    lushPitchDetunePhase = { 0.25f, 0.75f };
    lushPitchShimmerPhase = { 0.50f, 0.00f };
    resetGhostState();
    resetLoFiState();
    digitalTriangleState.fill(0.0f);
    multiTapDigitalTriangleState = {};
    resetCrystalState();
    resetPhaserState();
    resetGranularModeState();
    resetTapeIIState();
    resetColourState();
    resetTwinTapeState();
    resetDistortionState();
    multiTapLowpassState.fill(0.0f);
    multiTapLowpassState2.fill(0.0f);
    multiTapHighpassState.fill(0.0f);
    multiTapHighpassInput.fill(0.0f);
    multiTapPitchPhase = {};
    multiTapReversePitchPhase = {};
    multiTapLushShiftPhase = {};
    multiTapLushShimmerPhase = {{
        { 0.50f, 0.00f }, { 0.50f, 0.00f },
        { 0.50f, 0.00f }, { 0.50f, 0.00f }
    }};
    multiTapLushDetunePhase = {{
        { 0.25f, 0.75f }, { 0.25f, 0.75f },
        { 0.25f, 0.75f }, { 0.25f, 0.75f }
    }};
    duckEnvelope = 0.0f;
}

double AfterglowAudioProcessor::getTailLengthSeconds() const
{
    if (load(raw.freeze) > 0.5f)
        return 1200.0;

    const auto feedback = feedbackGainForPercentage(load(raw.feedback));
    double longestFreeTime = (load(raw.link) > 0.5f
                                ? load(raw.timeL)
                                : juce::jmax(load(raw.timeL), load(raw.timeR)))
                           / 1000.0;
    const bool linked = load(raw.link) > 0.5f;
    bool anySynced = load(raw.syncL) > 0.5f
                  || (! linked && load(raw.syncR) > 0.5f);
    if (load(raw.multiTap) > 0.5f)
    {
        longestFreeTime = 0.001;
        for (size_t tap = 0; tap < multiTapCount; ++tap)
            if (load(raw.tapEnabled[tap]) > 0.5f)
                longestFreeTime = juce::jmax(
                    longestFreeTime,
                    static_cast<double>(load(raw.tapTime[tap]) * 0.001f));
        anySynced = load(raw.multiTapSync) > 0.5f;
    }
    const auto longestDelay = anySynced
                            ? maximumDelaySeconds
                            : juce::jlimit(0.001, maximumDelaySeconds, longestFreeTime);

    if (feedback >= 0.999f)
        return 1200.0;

    double feedbackTail = longestDelay;
    if (feedback > 0.0001f)
    {
        const auto repeatsToMinus60Db = std::log(0.001)
            / std::log(static_cast<double>(feedback));
        feedbackTail *= repeatsToMinus60Db + 1.0;
    }

    double diffusionTail = 0.0;
    const float diffusionAmount = juce::jlimit(
        0.0f, 1.0f, load(raw.diffusionAmount) * 0.01f);
    if (diffusionAmount >= 0.01f)
    {
        const float coefficient = diffusionCoefficientForAmount(
            diffusionAmount);
        const double diffusionRepeats = std::log(0.001)
            / std::log(static_cast<double>(coefficient));
        const double sizeFraction = minimumDiffusionSizeFraction
            + (1.0 - minimumDiffusionSizeFraction)
                * juce::jlimit(0.0f, 1.0f,
                               load(raw.diffusionSize) * 0.01f);
        constexpr double longestDiffusionStageFraction = 0.397;
        diffusionTail = longestDelay * sizeFraction
                      * longestDiffusionStageFraction
                      * (diffusionRepeats + 1.0);
    }

    return juce::jlimit(0.0, 1200.0, feedbackTail + diffusionTail);
}

void AfterglowAudioProcessor::setDigitalDelayTarget(int channel, float delaySamples)
{
    auto& state = digitalDelay[static_cast<size_t>(channel)];
    state.requestedDelaySamples = delaySamples;

    if (state.crossfade < 1.0f
        || std::abs(state.requestedDelaySamples - state.targetDelaySamples) < 0.5f)
        return;

    state.previousDelaySamples = state.targetDelaySamples;
    state.targetDelaySamples = state.requestedDelaySamples;
    state.crossfade = 0.0f;
}

float AfterglowAudioProcessor::advanceTapeIITransport(
    TapeTransportState& state, float targetDelaySamples) noexcept
{
    const float maximumDelaySamples = static_cast<float>(
        juce::jmax(1, delayBuffer.getNumSamples() - 4));
    const float target = juce::jlimit(
        1.0f, maximumDelaySamples, targetDelaySamples);
    if (! std::isfinite(state.delaySamples)
        || ! std::isfinite(state.velocitySamplesPerSecond))
    {
        state.delaySamples = target;
        state.velocitySamplesPerSecond = 0.0f;
        return target;
    }

    const float sampleRate = static_cast<float>(
        juce::jmax(1.0, currentSampleRate));
    const float deltaTime = 1.0f / sampleRate;
    constexpr float transportFrequencyHz = 1.30f;
    constexpr float dampingRatio = 0.92f;
    const float angularFrequency = juce::MathConstants<float>::twoPi
                                 * transportFrequencyHz;
    const float error = target - state.delaySamples;
    const float acceleration = error * angularFrequency * angularFrequency
        - 2.0f * dampingRatio * angularFrequency
            * state.velocitySamplesPerSecond;
    state.velocitySamplesPerSecond += acceleration * deltaTime;

    // A moving playback head must not outrun the delay write head. Bounding
    // transport speed also gives large Time moves a physical acceleration,
    // glide and deceleration instead of a dry linear pitch ramp.
    const float maximumTransportSpeed = sampleRate * 0.55f;
    state.velocitySamplesPerSecond = juce::jlimit(
        -maximumTransportSpeed, maximumTransportSpeed,
        state.velocitySamplesPerSecond);
    state.delaySamples += state.velocitySamplesPerSecond * deltaTime;

    if (state.delaySamples <= 1.0f
        || state.delaySamples >= maximumDelaySamples)
    {
        state.delaySamples = juce::jlimit(
            1.0f, maximumDelaySamples, state.delaySamples);
        state.velocitySamplesPerSecond = 0.0f;
    }
    else if (std::abs(error) < 0.01f
             && std::abs(state.velocitySamplesPerSecond) < 0.01f)
    {
        state.delaySamples = target;
        state.velocitySamplesPerSecond = 0.0f;
    }

    return state.delaySamples;
}

float AfterglowAudioProcessor::advanceColourTransport(
    TapeTransportState& state, float targetDelaySamples) noexcept
{
    const float maximumDelaySamples = static_cast<float>(
        juce::jmax(1, delayBuffer.getNumSamples() - 4));
    const float target = juce::jlimit(
        1.0f, maximumDelaySamples, targetDelaySamples);
    if (! std::isfinite(state.delaySamples)
        || ! std::isfinite(state.velocitySamplesPerSecond))
    {
        state.delaySamples = target;
        state.velocitySamplesPerSecond = 0.0f;
        return target;
    }

    const float sampleRate = static_cast<float>(
        juce::jmax(1.0, currentSampleRate));
    const float error = target - state.delaySamples;

    // Colour uses a responsive virtual-clock read head rather than Tape II's
    // slow mechanical spring.  The target velocity follows the Time gesture
    // with a short, click-free easing interval.  Its asymmetric limits keep
    // the effective playback rate between one-quarter and four times normal:
    // an increasing delay can slow to 0.25x and a decreasing delay can rise
    // to 4x, but the read head never stalls, reverses or teleports.
    constexpr float trackingRatePerSecond = 32.0f;
    const float desiredVelocity = juce::jlimit(
        -3.0f * sampleRate, 0.75f * sampleRate,
        error * trackingRatePerSecond);
    const float velocityPole = std::exp(
        -juce::MathConstants<float>::twoPi * 24.0f / sampleRate);
    state.velocitySamplesPerSecond = velocityPole
        * state.velocitySamplesPerSecond
        + (1.0f - velocityPole) * desiredVelocity;

    const float step = state.velocitySamplesPerSecond / sampleRate;
    const float nextDelay = state.delaySamples + step;
    const bool reachesTarget = (error > 0.0f && nextDelay >= target)
                            || (error < 0.0f && nextDelay <= target);
    if (reachesTarget
        || (std::abs(error) < 0.002f
            && std::abs(state.velocitySamplesPerSecond) < 0.01f))
    {
        state.delaySamples = target;
        state.velocitySamplesPerSecond = 0.0f;
    }
    else
    {
        state.delaySamples = juce::jlimit(
            1.0f, maximumDelaySamples, nextDelay);
        if (state.delaySamples <= 1.0f
            || state.delaySamples >= maximumDelaySamples)
            state.velocitySamplesPerSecond = 0.0f;
    }

    return state.delaySamples;
}

void AfterglowAudioProcessor::resetTapeIIState() noexcept
{
    const float maximumDelaySamples = static_cast<float>(
        juce::jmax(1, delayBuffer.getNumSamples() - 4));
    const std::array<float, delayChannelCount> stereoDelay
    {
        tapeDelayL.getCurrentValue(), tapeDelayR.getCurrentValue()
    };
    for (size_t channel = 0; channel < tapeIITransport.size(); ++channel)
    {
        tapeIITransport[channel].delaySamples = juce::jlimit(
            1.0f, maximumDelaySamples, stereoDelay[channel]);
        tapeIITransport[channel].velocitySamplesPerSecond = 0.0f;
    }
    for (size_t tap = 0; tap < multiTapTapeIITransport.size(); ++tap)
    {
        multiTapTapeIITransport[tap].delaySamples = juce::jlimit(
            1.0f, maximumDelaySamples,
            multiTapDelayValue[tap].getCurrentValue());
        multiTapTapeIITransport[tap].velocitySamplesPerSecond = 0.0f;
    }

    tapeIILowpassState.fill(0.0f);
    tapeIILowpassState2.fill(0.0f);
    tapeIIHighpassState.fill(0.0f);
    tapeIIHighpassInput.fill(0.0f);
}

void AfterglowAudioProcessor::resetColourState() noexcept
{
    const float maximumDelaySamples = static_cast<float>(
        juce::jmax(1, delayBuffer.getNumSamples() - 4));
    const std::array<float, delayChannelCount> stereoDelay
    {
        tapeDelayL.getCurrentValue(), tapeDelayR.getCurrentValue()
    };
    for (size_t channel = 0; channel < colourTransport.size(); ++channel)
    {
        colourTransport[channel].delaySamples = juce::jlimit(
            1.0f, maximumDelaySamples, stereoDelay[channel]);
        colourTransport[channel].velocitySamplesPerSecond = 0.0f;
    }
    for (size_t tap = 0; tap < multiTapColourTransport.size(); ++tap)
    {
        for (auto& transport : multiTapColourTransport[tap])
        {
            transport.delaySamples = juce::jlimit(
                1.0f, maximumDelaySamples,
                multiTapDelayValue[tap].getCurrentValue());
            transport.velocitySamplesPerSecond = 0.0f;
        }
    }

    colourLowpassState.fill(0.0f);
    colourLowpassState2.fill(0.0f);
    colourHighpassState.fill(0.0f);
    colourHighpassInput.fill(0.0f);
    colourNoiseState = { 0x51ed270bu, 0x2f6e2b1du };
}

void AfterglowAudioProcessor::resetTwinTapeState() noexcept
{
    const float maximumDelaySamples = static_cast<float>(
        juce::jmax(1, delayBuffer.getNumSamples() - 4));
    const std::array<float, delayChannelCount> stereoDelay
    {
        tapeDelayL.getCurrentValue(), tapeDelayR.getCurrentValue()
    };
    for (size_t head = 0; head < twinTapeReverseTransport.size(); ++head)
    {
        twinTapeReverseTransport[head].delaySamples = juce::jlimit(
            1.0f, maximumDelaySamples, stereoDelay[head]);
        twinTapeReverseTransport[head].velocitySamplesPerSecond = 0.0f;
    }

    twinTapeForwardPhase = {};
    twinTapeReversePhase = {};
    twinTapeLowpassState = {};
    twinTapeAgePhase = { 0.0, 0.37 };
    twinTapeNoiseState = {{
        { 0x4f1bbcdcu, 0x7a2d6e93u },
        { 0x91e10da5u, 0xc3a5c85cu }
    }};
    twinTapeAgeModulation = {};
    twinTapeAgeModulation[0][0].noiseState = 0x6a09e667u;
    twinTapeAgeModulation[0][1].noiseState = 0xbb67ae85u;
    twinTapeAgeModulation[1][0].noiseState = 0x3c6ef372u;
    twinTapeAgeModulation[1][1].noiseState = 0xa54ff53au;
}

void AfterglowAudioProcessor::resetProcessingState() noexcept
{
    // Presets describe parameters, not the audio that happened to be in the
    // previous preset's feedback network.  Clear every recirculating and
    // stateful path together on the audio thread so loading a preset cannot
    // inherit a stale tail or briefly self-oscillate at the new settings.
    delayBuffer.clear();
    for (auto& stageBuffer : diffusionStageBuffer)
        stageBuffer.clear();
    wetFreeze.reset();
    freezeDuration.reset();
    writePosition = 0;
    diffusionWritePosition.fill(0);
    previousFreezeRequest = false;
    sequencerFreePhase = 0.0;
    sequencerOnceRunning = false;
    sequencerHeldNotes = 0;
    sequencerPhraseTriggered = false;
    previousSequencerCanonical = 1.0f;
    sequencerGateGain = 1.0f;
    activeSequencerStep.store(-1, std::memory_order_relaxed);

    lowpassState.fill(0.0f);
    highpassState.fill(0.0f);
    highpassInput.fill(0.0f);
    tapeLowpassState.fill(0.0f);
    tapeLowpassState2.fill(0.0f);
    tapeHighpassState.fill(0.0f);
    tapeHighpassInput.fill(0.0f);
    resetTapeIIState();
    resetColourState();
    resetTwinTapeState();
    chromeTapeLowpassState.fill(0.0f);
    chromeTapeLowpassState2.fill(0.0f);
    chromeTapeHighpassState.fill(0.0f);
    chromeTapeHighpassInput.fill(0.0f);
    bbdLowpassState.fill(0.0f);
    bbdLowpassState2.fill(0.0f);
    bbdHighpassState.fill(0.0f);
    bbdHighpassInput.fill(0.0f);
    analogLowpassState.fill(0.0f);
    analogLowpassState2.fill(0.0f);
    analogHighpassState.fill(0.0f);
    analogHighpassInput.fill(0.0f);
    hifiLowpassState.fill(0.0f);
    hifiHighpassState.fill(0.0f);
    hifiHighpassInput.fill(0.0f);
    resetGhostState();
    resetLoFiState();
    digitalTriangleState.fill(0.0f);
    multiTapDigitalTriangleState = {};
    resetCrystalState();
    resetPhaserState();
    resetGranularModeState();
    resetDistortionState();

    multiTapLowpassState.fill(0.0f);
    multiTapLowpassState2.fill(0.0f);
    multiTapHighpassState.fill(0.0f);
    multiTapHighpassInput.fill(0.0f);
    bbdNoiseState = { 0x9e3779b9u, 0x243f6a88u };
    analogNoiseState = { 0xd3a2646cu, 0xfd7046c5u };
    hifiNoiseState = { 0xb7e15162u, 0x8aed2a6bu };
    multiTapNoiseState =
    {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au
    };

    wowPhase = 0.0;
    flutterPhase = 0.0;
    modulationPhase = 0.0;
    diffusionPhaseA = 0.0;
    diffusionPhaseB = 0.37;
    pitchPhase = { 0.0f, 0.0f };
    reversePitchPhase = { 0.0f, 0.0f };
    lushPitchShiftPhase = { 0.0f, 0.0f };
    lushPitchDetunePhase = { 0.25f, 0.75f };
    lushPitchShimmerPhase = { 0.50f, 0.00f };
    multiTapPitchPhase = {};
    multiTapReversePitchPhase = {};
    multiTapLushShiftPhase = {};
    multiTapLushShimmerPhase = {{
        { 0.50f, 0.00f }, { 0.50f, 0.00f },
        { 0.50f, 0.00f }, { 0.50f, 0.00f }
    }};
    multiTapLushDetunePhase = {{
        { 0.25f, 0.75f }, { 0.25f, 0.75f },
        { 0.25f, 0.75f }, { 0.25f, 0.75f }
    }};
    duckEnvelope = 0.0f;
}

float AfterglowAudioProcessor::readDelaySample(int channel, float delaySamples) const
{
    const int length = delayBuffer.getNumSamples();
    if (length < 8)
        return 0.0f;

    delaySamples = juce::jlimit(1.0f, static_cast<float>(length - 4), delaySamples);
    float position = static_cast<float>(writePosition) - delaySamples;
    while (position < 0.0f)
        position += static_cast<float>(length);

    const int index0 = static_cast<int>(position);
    const int index1 = (index0 + 1) % length;
    const float fraction = position - static_cast<float>(index0);
    const auto* data = delayBuffer.getReadPointer(channel);
    return data[index0] + (data[index1] - data[index0]) * fraction;
}

float AfterglowAudioProcessor::readColourDelaySample(
    int channel, float delaySamples) const
{
    const int length = delayBuffer.getNumSamples();
    if (length < 8)
        return 0.0f;

    delaySamples = juce::jlimit(
        1.0f, static_cast<float>(length - 4), delaySamples);
    float position = static_cast<float>(writePosition) - delaySamples;
    while (position < 0.0f)
        position += static_cast<float>(length);

    const int index1 = static_cast<int>(position);
    const int index0 = (index1 + length - 1) % length;
    const int index2 = (index1 + 1) % length;
    const int index3 = (index1 + 2) % length;
    const float fraction = position - static_cast<float>(index1);
    const auto* data = delayBuffer.getReadPointer(channel);

    // Four-point cubic interpolation keeps both the sample value and its
    // slope continuous while the virtual clock moves.  This is deliberately
    // confined to Colour so existing modes and presets retain their exact
    // established interpolation and tone.
    const float y0 = data[index0];
    const float y1 = data[index1];
    const float y2 = data[index2];
    const float y3 = data[index3];
    const float a = 0.5f * (y2 - y0);
    const float b = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c * fraction + b) * fraction + a) * fraction + y1;
}

float AfterglowAudioProcessor::readDigitalDelay(int channel, float modulationSamples)
{
    auto& state = digitalDelay[static_cast<size_t>(channel)];
    if (state.crossfade >= 1.0f)
        return readDelaySample(channel, state.targetDelaySamples + modulationSamples);

    const float progress = juce::jlimit(0.0f, 1.0f, state.crossfade);
    const float smoothProgress = progress * progress * (3.0f - 2.0f * progress);
    const float previous = readDelaySample(channel, state.previousDelaySamples + modulationSamples);
    const float target = readDelaySample(channel, state.targetDelaySamples + modulationSamples);
    state.crossfade = juce::jmin(1.0f, state.crossfade + digitalCrossfadeStep);

    if (state.crossfade >= 1.0f)
        state.previousDelaySamples = state.targetDelaySamples;

    return previous + (target - previous) * smoothProgress;
}

float AfterglowAudioProcessor::readPitchDelay(int channel, float delaySamples,
                                               float pitchRatio) noexcept
{
    return readPitchDelayWithPhase(channel, delaySamples, pitchRatio, pitchPhase);
}

float AfterglowAudioProcessor::readPitchDelayWithPhase(
    int channel, float delaySamples, float pitchRatio,
    std::array<float, delayChannelCount>& phaseState) noexcept
{
    const auto channelIndex = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float phaseA = phaseState[channelIndex];
    float phaseB = phaseA + 0.5f;
    if (phaseB >= 1.0f)
        phaseB -= 1.0f;

    const float gainA = 0.5f - 0.5f * std::cos(
        juce::MathConstants<float>::twoPi * phaseA);
    const float gainB = 0.5f - 0.5f * std::cos(
        juce::MathConstants<float>::twoPi * phaseB);
    const float sampleA = readDelaySample(
        channel, delaySamples + (1.0f - phaseA) * pitchWindowSamples);
    const float sampleB = readDelaySample(
        channel, delaySamples + (1.0f - phaseB) * pitchWindowSamples);
    const float gainSum = juce::jmax(0.001f, gainA + gainB);

    const float safePitchRatio = juce::jlimit(0.25f, 4.0f, pitchRatio);
    const float phaseIncrement = (safePitchRatio - 1.0f)
                               / juce::jmax(1.0f, pitchWindowSamples);
    float nextPhase = phaseA + phaseIncrement;
    if (nextPhase >= 1.0f)
        nextPhase -= 1.0f;
    else if (nextPhase < 0.0f)
        nextPhase += 1.0f;
    phaseState[channelIndex] = nextPhase;

    const float shifted = (sampleA * gainA + sampleB * gainB) / gainSum;
    const float direct = readDelaySample(channel, delaySamples);
    const float ratioDistance = std::abs(safePitchRatio - 1.0f);
    const float shiftBlend = juce::jlimit(0.0f, 1.0f, ratioDistance * 100.0f);
    return sanitiseSample(direct + (shifted - direct) * shiftBlend, 16.0f);
}

float AfterglowAudioProcessor::readGrainDelayWithPhase(
    int channel, float delaySamples, float pitchRatio,
    float grainWindowSamples, float scatterSamples,
    std::array<float, delayChannelCount>& phaseState) noexcept
{
    const auto channelIndex = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float safeWindow = juce::jlimit(
        16.0f, static_cast<float>(currentSampleRate * 0.25),
        grainWindowSamples);
    const float safeRatio = juce::jlimit(0.25f, 4.0f, pitchRatio);
    const float safeScatter = juce::jlimit(
        0.0f, safeWindow * 0.45f, scatterSamples);
    const float basePhase = phaseState[channelIndex];
    float weightedSample = 0.0f;
    float gainSum = 0.0f;

    // Four equally spaced, Hann-windowed forward grains keep the overlap
    // energy constant.  Each grain stays behind the write head even when
    // transposed, so extreme positive shifts never request future samples.
    for (int grain = 0; grain < 4; ++grain)
    {
        float phase = basePhase + static_cast<float>(grain) * 0.25f;
        phase -= std::floor(phase);
        const float gain = 0.5f - 0.5f * std::cos(
            juce::MathConstants<float>::twoPi * phase);
        const float pitchOffset = safeRatio >= 1.0f
            ? (1.0f - phase) * safeWindow * (safeRatio - 1.0f)
            : phase * safeWindow * (1.0f - safeRatio);
        const double motionTurns = grainMotionPhase
            + static_cast<double>(grain) * 0.217
            + static_cast<double>(channel) * 0.371;
        const float scatter = safeScatter * static_cast<float>(std::sin(
            juce::MathConstants<double>::twoPi * motionTurns));
        const float readDelay = juce::jlimit(
            1.0f, static_cast<float>(maximumDelaySeconds * currentSampleRate),
            delaySamples + pitchOffset + scatter + safeScatter);
        weightedSample += readDelaySample(channel, readDelay) * gain;
        gainSum += gain;
    }

    float nextPhase = basePhase + 1.0f / safeWindow;
    if (nextPhase >= 1.0f)
        nextPhase -= 1.0f;
    phaseState[channelIndex] = nextPhase;
    return sanitiseSample(
        weightedSample / juce::jmax(0.001f, gainSum), 16.0f);
}

float AfterglowAudioProcessor::readReversePitchDelay(
    int channel, float spliceSamples, float pitchRatio) noexcept
{
    return readReversePitchDelayWithPhase(
        channel, spliceSamples, pitchRatio, reversePitchPhase, true);
}

float AfterglowAudioProcessor::readReversePitchDelayWithPhase(
    int channel, float spliceSamples, float pitchRatio,
    std::array<float, delayChannelCount>& phaseState,
    bool emphasiseShortSplices) noexcept
{
    const auto channelIndex = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    const float maximumSplice = static_cast<float>(
        juce::jmax(32, delayBuffer.getNumSamples() - 4));
    const float safeSplice = juce::jlimit(32.0f, maximumSplice,
                                          spliceSamples);
    const float safePitchRatio = juce::jlimit(0.25f, 4.0f, pitchRatio);
    const float phaseA = phaseState[channelIndex];
    float phaseB = phaseA + 0.5f;
    if (phaseB >= 1.0f)
        phaseB -= 1.0f;

    float gainA = 0.5f - 0.5f * std::cos(
        juce::MathConstants<float>::twoPi * phaseA);
    float gainB = 0.5f - 0.5f * std::cos(
        juce::MathConstants<float>::twoPi * phaseB);
    if (emphasiseShortSplices)
    {
        // RevPitch's Delay controls are splice sizes, not conventional tap
        // offsets.  A permanently broad Hann overlap made sub-40 ms splices
        // sound too smooth and hid the deliberate granular articulation of
        // very short settings.  Progressively focus only those windows while
        // retaining zero-valued boundaries, constant overlap gain and the
        // existing click-safe behaviour at normal delay lengths.
        const float fullFocusSamples = static_cast<float>(currentSampleRate)
                                     * 0.012f;
        const float noFocusSamples = static_cast<float>(currentSampleRate)
                                   * 0.040f;
        const float shortSpliceAmount = 1.0f - juce::jlimit(
            0.0f, 1.0f,
            (safeSplice - fullFocusSamples)
                / juce::jmax(1.0f, noFocusSamples - fullFocusSamples));
        const float pitchDistance = juce::jlimit(
            0.0f, 1.0f,
            std::abs(std::log2(safePitchRatio)) * 0.5f);
        const float windowExponent = 1.0f + shortSpliceAmount
            * (0.90f + pitchDistance * 1.10f);
        gainA = std::pow(juce::jmax(0.0f, gainA), windowExponent);
        gainB = std::pow(juce::jmax(0.0f, gainB), windowExponent);
    }
    const float delayA = 1.0f + phaseA * (safeSplice - 1.0f);
    const float delayB = 1.0f + phaseB * (safeSplice - 1.0f);
    const float sampleA = readDelaySample(channel, delayA);
    const float sampleB = readDelaySample(channel, delayB);
    const float gainSum = juce::jmax(0.001f, gainA + gainB);

    const float phaseIncrement = (1.0f + safePitchRatio)
                               / juce::jmax(1.0f, safeSplice - 1.0f);
    float nextPhase = phaseA + phaseIncrement;
    if (nextPhase >= 1.0f)
        nextPhase -= 1.0f;
    phaseState[channelIndex] = nextPhase;

    return sanitiseSample((sampleA * gainA + sampleB * gainB) / gainSum,
                          16.0f);
}

float AfterglowAudioProcessor::processDiffusion(float sample, int channel,
                                                 float amount,
                                                 float spanSamples,
                                                 int bank) noexcept
{
    if (channel < 0 || channel >= delayChannelCount
        || bank < 0 || bank >= diffusionBankCount
        || spanSamples < 4.0f)
        return sample;

    // Keep each all-pass bank fed even while its audible mix is zero.
    // Otherwise the advancing write heads expose stale samples when DIFF AMT
    // rises from zero, making only the upward adjustment click/glitch.
    const float safeAmount = diffusionCoefficientForAmount(amount);
    const float safeSpan = juce::jlimit(
        4.0f,
        static_cast<float>(currentSampleRate * maximumDiffusionSeconds),
        spanSamples);
    const float modulationDepth = juce::jmin(
        safeSpan * 0.0025f,
        static_cast<float>(currentSampleRate
                           * maximumDiffusionModulationSeconds))
        * safeAmount * safeAmount;
    const double channelPhase = channel == 0 ? 0.0 : 0.173;
    const float motionA = safeAmount <= 0.0f ? 0.0f
        : static_cast<float>(std::sin(
        juce::MathConstants<double>::twoPi
            * (diffusionPhaseA + channelPhase))) * modulationDepth;
    const float motionB = safeAmount <= 0.0f ? 0.0f
        : static_cast<float>(std::sin(
        juce::MathConstants<double>::twoPi
            * (diffusionPhaseB - channelPhase))) * modulationDepth;
    float stageInput = sanitiseSample(sample, 16.0f);

    for (int stage = 0; stage < diffusionStageCount; ++stage)
    {
        const auto stageIndex = static_cast<size_t>(stage);
        auto& stageBuffer = diffusionStageBuffer[stageIndex];
        const int bufferLength = stageBuffer.getNumSamples();
        if (bufferLength < 4)
            return sample;

        const float pairedMotion = stage < 2 ? motionA : motionB;
        const float signedMotion = (stage & 1) == 0
                                 ? pairedMotion : -pairedMotion;
        const float delaySamples = juce::jlimit(
            1.0f, static_cast<float>(bufferLength - 2),
            safeSpan
                * diffusionStageFractions[static_cast<size_t>(channel)]
                                         [stageIndex]
                + signedMotion);
        float readPosition = static_cast<float>(
            diffusionWritePosition[stageIndex]) - delaySamples;
        if (readPosition < 0.0f)
            readPosition += static_cast<float>(bufferLength);

        const int indexA = static_cast<int>(readPosition);
        const int indexB = indexA + 1 < bufferLength ? indexA + 1 : 0;
        const float fraction = readPosition - static_cast<float>(indexA);
        const int bufferChannel = bank * delayChannelCount + channel;
        const float delayedA = stageBuffer.getSample(bufferChannel, indexA);
        const float delayedB = stageBuffer.getSample(bufferChannel, indexB);
        const float delayed = delayedA + fraction * (delayedB - delayedA);
        constexpr std::array<float, diffusionStageCount> coefficientScale
        {
            0.96f, 1.00f, 0.98f, 0.94f
        };
        const float coefficient = juce::jmin(
            0.97f, safeAmount * coefficientScale[stageIndex]);
        const float stageOutput = delayed - coefficient * stageInput;
        const float stageWrite = stageInput + coefficient * stageOutput;
        stageBuffer.setSample(bufferChannel,
                              diffusionWritePosition[stageIndex],
                              sanitiseSample(stageWrite, 16.0f));
        stageInput = sanitiseSample(stageOutput, 16.0f);
    }

    // With a zero coefficient the all-pass chain still acts as a delay.
    // Smoothly introduce that path over the first 10% rather than suddenly
    // switching from the undelayed sample to the complete cascade at 1%.
    const float entry = juce::jlimit(0.0f, 1.0f, amount * 10.0f);
    const float blend = entry * entry * (3.0f - 2.0f * entry);
    return sample + (stageInput - sample) * blend;
}

float AfterglowAudioProcessor::nextNoiseSample(uint32_t& state) noexcept
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<float>(state & 0x00ffffffu) * (2.0f / 16777215.0f) - 1.0f;
}

float AfterglowAudioProcessor::processAllpass(float sample, float coefficient,
                                               AllpassState& state) noexcept
{
    const float output = coefficient * sample + state.previousInput
                       - coefficient * state.previousOutput;
    state.previousInput = sample;
    state.previousOutput = output;
    return output;
}

float AfterglowAudioProcessor::processGhostFrequencyShift(float sample, int channel) noexcept
{
    const auto channelIndex = static_cast<size_t>(juce::jlimit(
        0, delayChannelCount - 1, channel));
    return processGhostFrequencyShift(sample, channel,
                                      ghostHilbertA[channelIndex],
                                      ghostHilbertB[channelIndex]);
}

float AfterglowAudioProcessor::processGhostFrequencyShift(
    float sample, int channel, HilbertPath& hilbertA,
    HilbertPath& hilbertB) noexcept
{
    static constexpr std::array<float, ghostHilbertStages> coefficientsA
    {
        0.16175850f, 0.73302895f, 0.94534970f, 0.99059916f
    };
    static constexpr std::array<float, ghostHilbertStages> coefficientsB
    {
        0.47940087f, 0.87621849f, 0.97659759f, 0.99749926f
    };

    const auto channelIndex = static_cast<size_t>(juce::jlimit(0, delayChannelCount - 1,
                                                               channel));
    float quadratureA = sample;
    float quadratureB = sample;
    for (size_t stage = 0; stage < ghostHilbertStages; ++stage)
    {
        quadratureA = processAllpass(quadratureA, coefficientsA[stage],
                                     hilbertA[stage]);
        quadratureB = processAllpass(quadratureB, coefficientsB[stage],
                                     hilbertB[stage]);
    }

    constexpr float quadratureGain = 0.70710678f;
    const float shifted = quadratureA * ghostOscillatorCos[channelIndex]
                        - quadratureB * ghostOscillatorSin[channelIndex];
    return shifted * quadratureGain;
}

void AfterglowAudioProcessor::updateGhostOscillatorIncrements(
    float shiftHz, float detuneHz) noexcept
{
    shiftHz = juce::jlimit(
        -maximumGhostShiftHz, maximumGhostShiftHz, shiftHz);
    detuneHz = juce::jlimit(
        0.0f, maximumGhostDetuneHz, detuneHz);
    const float maximumFrequency = static_cast<float>(
        juce::jmax(1.0, currentSampleRate * 0.45));

    for (int channel = 0; channel < delayChannelCount; ++channel)
    {
        const auto index = static_cast<size_t>(channel);
        const float detuneOffset = channel == 0 ? detuneHz * 0.5f
                                                : -detuneHz * 0.5f;
        const float frequency = juce::jlimit(
            -maximumFrequency, maximumFrequency, shiftHz + detuneOffset);
        const float increment = juce::MathConstants<float>::twoPi * frequency
                              / static_cast<float>(currentSampleRate);
        ghostOscillatorSinIncrement[index] = std::sin(increment);
        ghostOscillatorCosIncrement[index] = std::cos(increment);
    }
}

void AfterglowAudioProcessor::advanceGhostOscillators() noexcept
{
    for (size_t channel = 0; channel < ghostOscillatorSin.size(); ++channel)
    {
        const float nextSin = ghostOscillatorSin[channel]
                                * ghostOscillatorCosIncrement[channel]
                            + ghostOscillatorCos[channel]
                                * ghostOscillatorSinIncrement[channel];
        const float nextCos = ghostOscillatorCos[channel]
                                * ghostOscillatorCosIncrement[channel]
                            - ghostOscillatorSin[channel]
                                * ghostOscillatorSinIncrement[channel];
        ghostOscillatorSin[channel] = nextSin;
        ghostOscillatorCos[channel] = nextCos;

        if (++ghostOscillatorSamples[channel] < 4096u)
            continue;

        const float magnitude = std::sqrt(nextSin * nextSin
                                        + nextCos * nextCos);
        if (magnitude > 0.0001f)
        {
            ghostOscillatorSin[channel] /= magnitude;
            ghostOscillatorCos[channel] /= magnitude;
        }
        else
        {
            ghostOscillatorSin[channel] = 0.0f;
            ghostOscillatorCos[channel] = 1.0f;
        }
        ghostOscillatorSamples[channel] = 0;
    }
}

void AfterglowAudioProcessor::resetGhostState() noexcept
{
    ghostLowpassState.fill(0.0f);
    ghostHighpassState.fill(0.0f);
    ghostHighpassInput.fill(0.0f);
    for (auto& path : ghostHilbertA)
        path.fill({});
    for (auto& path : ghostHilbertB)
        path.fill({});
    for (auto& tap : multiTapGhostHilbertA)
        for (auto& path : tap)
            path.fill({});
    for (auto& tap : multiTapGhostHilbertB)
        for (auto& path : tap)
            path.fill({});
    ghostOscillatorSin.fill(0.0f);
    ghostOscillatorCos.fill(1.0f);
    ghostOscillatorSamples.fill(0);
}

void AfterglowAudioProcessor::resetLoFiState() noexcept
{
    lofiLowpassState.fill(0.0f);
    lofiLowpassState2.fill(0.0f);
    lofiHighpassState.fill(0.0f);
    lofiHighpassInput.fill(0.0f);
    lofiNoiseState = { 0x85ebca6bu, 0xc2b2ae35u };
    lofiSlowModulation = {};
    lofiScrapeModulation = {};
    lofiSlowModulation[0].noiseState = 0x27d4eb2du;
    lofiSlowModulation[1].noiseState = 0x165667b1u;
    lofiScrapeModulation[0].noiseState = 0xd3a2646cu;
    lofiScrapeModulation[1].noiseState = 0xfd7046c5u;
}

void AfterglowAudioProcessor::resetCrystalState() noexcept
{
    crystalLowpassState.fill(0.0f);
    crystalHighpassState.fill(0.0f);
    crystalHighpassInput.fill(0.0f);
    for (auto& channel : crystalAgeLowpassState)
        channel.fill(0.0f);
    crystalTriangleState.fill(0.0f);
    multiTapCrystalTriangleState = {};
    crystalPhase = 0.0;
}

void AfterglowAudioProcessor::resetPhaserState() noexcept
{
    for (auto& channel : phaserAllpassState)
        channel.fill({});
    phaserFeedbackState.fill(0.0f);
}

void AfterglowAudioProcessor::resetGranularModeState() noexcept
{
    grainPhase = { 0.0f, 0.25f };
    multiTapGrainPhase = {{
        { 0.00f, 0.25f }, { 0.19f, 0.44f },
        { 0.38f, 0.63f }, { 0.57f, 0.82f }
    }};
    grainMotionPhase = 0.0;
    pureReversePhase.fill(0.0f);
    reverseForwardPhase.fill(0.0f);
    chaosPhase.fill(0.0f);
    reverseChaosPhase.fill(0.0f);
    multiTapPureReversePhase = {};
    multiTapReverseForwardPhase = {};
    multiTapChaosPhase = {};
    multiTapReverseChaosPhase = {};
    chaosTimeModulation = {};
    chaosPitchModulation = {};
    chaosTimeModulation[0].noiseState = 0x9e3779b9u;
    chaosTimeModulation[1].noiseState = 0x243f6a88u;
    chaosPitchModulation[0].noiseState = 0xb7e15162u;
    chaosPitchModulation[1].noiseState = 0x8aed2a6bu;
    for (auto& path : reverseForwardLowpassState)
        path.fill(0.0f);
    for (auto& path : reverseForwardHighpassState)
        path.fill(0.0f);
    for (auto& path : reverseForwardHighpassInput)
        path.fill(0.0f);
}

float AfterglowAudioProcessor::nextRandomModulation(RandomModulator& modulator,
                                                     float rateHz) noexcept
{
    if (modulator.samplesRemaining <= 0)
    {
        const float safeRate = juce::jlimit(0.02f, 8000.0f, rateHz);
        const float durationVariation = 0.70f
                                      + 0.60f * (nextNoiseSample(modulator.noiseState)
                                                 * 0.5f + 0.5f);
        const int duration = juce::jmax(
            1, juce::roundToInt(static_cast<float>(currentSampleRate)
                                / safeRate * durationVariation));
        modulator.target = nextNoiseSample(modulator.noiseState);
        modulator.step = (modulator.target - modulator.value)
                       / static_cast<float>(duration);
        modulator.samplesRemaining = duration;
    }

    modulator.value += modulator.step;
    --modulator.samplesRemaining;
    return modulator.value;
}

void AfterglowAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    lastProcessBlockMs.store(
        juce::Time::getMillisecondCounter(), std::memory_order_relaxed);
    lastCallbackWasBypassed.store(false, std::memory_order_relaxed);
    juce::ScopedNoDenormals noDenormals;
    processMidiControllers(midi);

    const int sampleCount = buffer.getNumSamples();
    const int hostChannelCount = buffer.getNumChannels();
    const int activeChannelCount = juce::jmin(delayChannelCount, hostChannelCount);

    for (int channel = activeChannelCount; channel < hostChannelCount; ++channel)
        buffer.clear(channel, 0, sampleCount);

    if (sampleCount <= 0 || activeChannelCount <= 0 || delayBuffer.getNumSamples() < 8)
        return;

    if (pendingProcessingReset.exchange(false, std::memory_order_acq_rel))
        resetProcessingState();

    const bool sequenceEnabled = load(raw.sequencerEnabled) >= 0.5f;
    bool sequenceProcessing = sequenceEnabled;
    const bool timesLinked = load(raw.link) > 0.5f;
    const bool leftSynced = load(raw.syncL) > 0.5f;
    const bool rightSynced = timesLinked
        ? leftSynced : load(raw.syncR) > 0.5f;
    const bool multiTapSynced = load(raw.multiTapSync) > 0.5f;
    const bool hostSync = load(raw.sequencerHostSync) >= 0.5f;
    const auto sequenceDirection
        = static_cast<afterglow::sequencer::Direction>(
            juce::jlimit(0, 5, static_cast<int>(std::lround(
                load(raw.sequencerDirection)))));
    const bool onceMode = sequenceDirection == afterglow::sequencer::Direction::once;

    juce::Optional<juce::AudioPlayHead::PositionInfo> hostPosition;
    if (leftSynced || rightSynced || multiTapSynced
        || load(raw.freezeSync) > 0.5f
        || (sequenceEnabled && hostSync
            && sequenceDirection
                != afterglow::sequencer::Direction::played))
        if (auto* playhead = getPlayHead())
            hostPosition = playhead->getPosition();

    double bpm = 120.0;
    if (hostPosition.hasValue())
        if (const auto hostBpm = hostPosition->getBpm())
            if (std::isfinite(*hostBpm) && *hostBpm > 0.0)
                bpm = juce::jlimit(10.0, 1000.0, *hostBpm);

    sequencerPhraseTriggered = false;
    int onceTriggerOffset = 0;
    if (! sequenceEnabled || ! onceMode)
        sequencerOnceRunning = false;
    if (sequenceEnabled && onceMode)
        for (const auto metadata : midi)
            if (metadata.getMessage().isNoteOn())
            {
                sequencerPhraseTriggered = true;
                onceTriggerOffset = juce::jlimit(0, sampleCount - 1,
                                                metadata.samplePosition);
            }
    if (sequencerPhraseTriggered && onceMode)
    {
        sequencerOnceRunning = true;
        previousSequencerCanonical = 0.5f;
    }
    sequenceProcessing = sequenceEnabled && (! onceMode || sequencerOnceRunning);
    if (sequenceEnabled
        && sequenceDirection == afterglow::sequencer::Direction::played)
    {
        for (const auto metadata : midi)
        {
            const auto message = metadata.getMessage();
            if (message.isNoteOn())
            {
                if (sequencerHeldNotes == 0)
                    sequencerPhraseTriggered = true;
                ++sequencerHeldNotes;
            }
            else if (message.isNoteOff())
            {
                sequencerHeldNotes = juce::jmax(0,
                                                sequencerHeldNotes - 1);
            }
            else if (message.isAllNotesOff() || message.isAllSoundOff())
            {
                sequencerHeldNotes = 0;
            }
        }
    }
    else
    {
        sequencerHeldNotes = 0;
    }

    std::array<float, afterglow::sequencer::stepCount> sequenceSteps {};
    float sequenceMinimum = 1.0f;
    float sequenceMaximum = 0.0f;
    if (sequenceProcessing)
    {
        for (int step = 0; step < afterglow::sequencer::stepCount; ++step)
        {
            const auto index = static_cast<size_t>(step);
            sequenceSteps[index] = juce::jlimit(
                0.0f, 1.0f, load(raw.sequencerSteps[index]));
            sequenceMinimum = juce::jmin(sequenceMinimum,
                                          sequenceSteps[index]);
            sequenceMaximum = juce::jmax(sequenceMaximum,
                                          sequenceSteps[index]);
        }
    }

    const bool sequenceBipolar = load(raw.sequencerBipolar) >= 0.5f;
    const bool sequenceUnipolarNegative = ! sequenceBipolar
        && load(raw.sequencerUnipolarNegative) >= 0.5f;
    const auto modulatedSequenceControl =
        [this, sequenceProcessing, sequenceBipolar,
         sequenceUnipolarNegative](
            int targetChoice, const std::atomic<float>* parameter)
        {
            const float base = load(parameter);
            return sequenceProcessing
                ? sequencerModulatedValue(
                      targetChoice, base, previousSequencerCanonical,
                      sequenceBipolar, sequenceUnipolarNegative)
                : base;
        };
    const float sequencePeak = juce::jlimit(
        -1.0f, 1.0f, modulatedSequenceControl(
            afterglow::sequencer::sequencerDepthTargetChoice,
            raw.sequencerPeak));
    const float sequenceMove = juce::jlimit(
        -1.0f, 1.0f, modulatedSequenceControl(
            afterglow::sequencer::sequencerOffsetTargetChoice,
            raw.sequencerMove));
    if (sequenceProcessing
        && (std::abs(sequencePeak) > 0.000001f
            || std::abs(sequenceMove) > 0.000001f))
    {
        for (auto& value : sequenceSteps)
            value = afterglow::sequencer::applyDepthOffset(
                value, sequenceMinimum, sequenceMaximum,
                sequencePeak, sequenceMove, sequenceBipolar);
    }

    const int sequenceRate = juce::jlimit(
        0, afterglow::sequencer::rateChoiceCount - 1,
        static_cast<int>(std::lround(load(raw.sequencerRate))));
    const double beatsPerStep = afterglow::sequencer::beatsForRate(sequenceRate);
    const double phaseIncrement = bpm > 0.0
        ? bpm / (60.0 * beatsPerStep * currentSampleRate) : 0.0;
    if (sequenceEnabled && sequencerPhraseTriggered)
        sequencerFreePhase = onceMode
            ? -static_cast<double>(onceTriggerOffset) * phaseIncrement : 0.0;

    double sequenceGatePhaseAtBlockStart = sequencerFreePhase;
    double sequencePhase = sequencerFreePhase
                         + 0.5 * static_cast<double>(sampleCount)
                             * phaseIncrement;
    if (sequenceEnabled && hostSync
        && sequenceDirection != afterglow::sequencer::Direction::played
        && ! onceMode
        && hostPosition.hasValue())
        if (const auto ppq = hostPosition->getPpqPosition())
            if (std::isfinite(*ppq))
            {
                sequencePhase = *ppq / beatsPerStep;
                sequenceGatePhaseAtBlockStart = sequencePhase;
            }

    if (sequenceEnabled)
        sequencerFreePhase += static_cast<double>(sampleCount) * phaseIncrement;
    if (sequenceEnabled && ! onceMode && sequencerFreePhase > 1048576.0)
        sequencerFreePhase = std::fmod(
            sequencerFreePhase,
            static_cast<double>(afterglow::sequencer::stepCount * 8));

    // START and END define the range that produces the current sequence
    // value, so use the previous stable value for their modulation.  This
    // keeps range animation deterministic and avoids a circular dependency.
    const auto modulatedStart = modulatedSequenceControl(
        afterglow::sequencer::sequencerStartTargetChoice,
        raw.sequencerStart);
    const auto modulatedEnd = modulatedSequenceControl(
        afterglow::sequencer::sequencerEndTargetChoice,
        raw.sequencerEnd);
    const int firstSequenceStep = juce::jlimit(
        1, afterglow::sequencer::stepCount - 1,
        static_cast<int>(std::lround(modulatedStart))) - 1;
    const int lastSequenceStep = juce::jlimit(
        firstSequenceStep + 2, afterglow::sequencer::stepCount,
        static_cast<int>(std::lround(modulatedEnd))) - 1;
    std::array<afterglow::sequencer::GateStepMode,
               afterglow::sequencer::stepCount> sequenceGateModes {};
    for (int step = 0; step < afterglow::sequencer::stepCount; ++step)
        sequenceGateModes[static_cast<size_t>(step)] =
            afterglow::sequencer::gateStepModeFromChoice(
                load(raw.sequencerGateSteps[static_cast<size_t>(step)]));
    const float sequenceGateShortLength = juce::jlimit(
        0.10f, 0.60f, modulatedSequenceControl(
            afterglow::sequencer::sequencerGateShortTargetChoice,
            raw.sequencerGateShortLength));
    const float sequenceGateLongLength = juce::jlimit(
        0.65f, 0.95f, modulatedSequenceControl(
            afterglow::sequencer::sequencerGateLongTargetChoice,
            raw.sequencerGateLongLength));
    const int sequenceGateMode = juce::jlimit(
        0, 3, juce::roundToInt(load(raw.sequencerGateMode)));
    int currentSequenceStep = -1;
    const int onceLength = lastSequenceStep - firstSequenceStep + 1;
    const bool onceBlockRunning = onceMode && sequencerOnceRunning;
    const bool sequenceActive = sequenceEnabled && (! onceMode
        || (onceBlockRunning && sequencePhase >= 0.0 && sequencePhase < onceLength));
    if (onceBlockRunning && sequencerFreePhase >= onceLength)
        sequencerOnceRunning = false;
    sequenceProcessing = sequenceActive;
    float sequenceCanonical = onceMode ? 0.5f : 1.0f;
    if (sequenceActive)
    {
        const auto position = afterglow::sequencer::positionForPhase(
            sequencePhase, lastSequenceStep - firstSequenceStep + 1,
            sequenceDirection);
        currentSequenceStep = firstSequenceStep + position.current;
    }
    if (sequenceActive)
    {
        const float sequenceAttack = juce::jlimit(
            0.0f, 1.0f, modulatedSequenceControl(
                afterglow::sequencer::sequencerAttackTargetChoice,
                raw.sequencerAttack));
        const float sequenceRelease = juce::jlimit(
            0.0f, 1.0f, modulatedSequenceControl(
                afterglow::sequencer::sequencerReleaseTargetChoice,
                raw.sequencerRelease));
        sequenceCanonical = afterglow::sequencer::evaluate(
            sequenceSteps, sequencePhase, firstSequenceStep,
            lastSequenceStep, sequenceDirection,
            sequenceAttack, sequenceRelease,
            &currentSequenceStep);
    }
    previousSequencerCanonical = sequenceCanonical;
    activeSequencerStep.store(currentSequenceStep, std::memory_order_relaxed);

    const auto sequenced = [this, sequenceCanonical, sequenceBipolar,
                            sequenceUnipolarNegative, sequenceProcessing](
        int targetChoice, const std::atomic<float>* parameter)
    {
        if (! sequenceProcessing)
            return load(parameter);
        return sequencerModulatedValue(
            targetChoice, load(parameter), sequenceCanonical,
            sequenceBipolar, sequenceUnipolarNegative);
    };
    const auto sequencedWithValueParameter
        = [this, sequenceCanonical, sequenceBipolar,
           sequenceUnipolarNegative, sequenceProcessing](
            int targetChoice, const std::atomic<float>* parameter,
            juce::RangedAudioParameter* valueParameter)
    {
        if (! sequenceProcessing)
            return load(parameter);
        return sequencerModulatedValue(
            targetChoice, load(parameter), sequenceCanonical,
            sequenceBipolar, sequenceUnipolarNegative, valueParameter);
    };

    float leftMs = sequenced(1, raw.timeL);
    float rightMs = timesLinked ? leftMs : sequenced(2, raw.timeR);

    if (leftSynced || rightSynced || multiTapSynced)
    {
        if (leftSynced)
        {
            const auto modulatedLeftDivision = sequencedWithValueParameter(
                1, raw.divisionL, sequencerTimeDivisionParameters[0]);
            const auto leftIndex = juce::jlimit(
                0, static_cast<int>(tempoDivisionBeats.size()) - 1,
                static_cast<int>(std::lround(modulatedLeftDivision)));
            leftMs = static_cast<float>((60000.0 / bpm)
                                        * tempoDivisionBeats[static_cast<size_t>(leftIndex)]);
        }

        if (timesLinked)
        {
            rightMs = leftMs;
        }
        else if (rightSynced)
        {
            const auto rightIndex = juce::jlimit(
                0, static_cast<int>(tempoDivisionBeats.size()) - 1,
                static_cast<int>(std::lround(sequencedWithValueParameter(
                    2, raw.divisionR, sequencerTimeDivisionParameters[1]))));
            rightMs = static_cast<float>((60000.0 / bpm)
                                         * tempoDivisionBeats[static_cast<size_t>(rightIndex)]);
        }
    }

    const int delayLength = delayBuffer.getNumSamples();
    const float maximumDelaySamples = static_cast<float>(delayLength - 4);
    const std::array<float, delayChannelCount> targetDelay
    {
        juce::jlimit(1.0f, maximumDelaySamples,
                     leftMs * static_cast<float>(currentSampleRate / 1000.0)),
        juce::jlimit(1.0f, maximumDelaySamples,
                     rightMs * static_cast<float>(currentSampleRate / 1000.0))
    };
    const int selectedMode = juce::jlimit(0, delayModeCount - 1,
        static_cast<int>(std::lround(load(raw.mode))));
    const int selectedDelayStyle = juce::jlimit(
        DelayStyleIndex::single, DelayStyleIndex::quad,
        static_cast<int>(std::lround(load(raw.delayStyle))));
    // The allpass cascade is causal and has an immediate component.  Keep the
    // primary read head at the selected Time so changing Diffusion Size grows
    // the cloud after the tap instead of pulling the audible tap earlier.
    const std::array<float, delayChannelCount> straightTargetDelay = targetDelay;

    std::array<float, multiTapCount> targetTapDelay {};
    for (size_t tap = 0; tap < multiTapCount; ++tap)
    {
        const int tapTarget = 3 + static_cast<int>(tap) * 3;
        float tapMs = sequenced(tapTarget, raw.tapTime[tap]);
        if (multiTapSynced)
        {
            const int division = juce::jlimit(
                0, static_cast<int>(tempoDivisionBeats.size()) - 1,
                static_cast<int>(std::lround(sequencedWithValueParameter(
                    tapTarget, raw.tapDivision[tap],
                    sequencerTimeDivisionParameters[2 + tap]))));
            tapMs = static_cast<float>((60000.0 / bpm)
                * tempoDivisionBeats[static_cast<size_t>(division)]);
        }
        targetTapDelay[tap] = juce::jlimit(
            1.0f, maximumDelaySamples,
            tapMs * static_cast<float>(currentSampleRate * 0.001));
        multiTapPanValue[tap].setTargetValue(juce::jlimit(
            -1.0f, 1.0f,
            sequenced(tapTarget + 1, raw.tapPan[tap]) * 0.01f));
        multiTapLevelValue[tap].setTargetValue(juce::jlimit(
            0.0f, 1.0f,
            sequenced(tapTarget + 2, raw.tapLevel[tap]) * 0.01f));
        multiTapEnabledValue[tap].setTargetValue(
            load(raw.tapEnabled[tap]) > 0.5f ? 1.0f : 0.0f);
    }
    const bool multiTapTarget = load(raw.multiTap) > 0.5f
                             && selectedMode != ModeIndex::twinTape;
    for (size_t tap = 0; tap < multiTapCount; ++tap)
        multiTapDelayValue[tap].setTargetValue(targetTapDelay[tap]);
    multiTapBlend.setTargetValue(multiTapTarget ? 1.0f : 0.0f);

    const bool freezeRequested = load(raw.freeze) > 0.5f;
    if (freezeRequested && ! previousFreezeRequest)
        freezeGeneration.fetch_add(1, std::memory_order_acq_rel);
    previousFreezeRequest = freezeRequested;
    const bool freezeSync = load(raw.freezeSync) > 0.5f;
    double freezeBeatsPerBar = 4.0;
    if (freezeSync && hostPosition.hasValue())
        if (const auto signature = hostPosition->getTimeSignature())
            if (signature->numerator > 0 && signature->denominator > 0)
                freezeBeatsPerBar = 4.0 * signature->numerator / signature->denominator;
    wetFreeze.setBufferMilliseconds(load(raw.freezeBuffer));
    freezeDuration.beginBlock(freezeRequested, load(raw.freezeTime),
        currentSampleRate, freezeGeneration.load(std::memory_order_acquire),
        freezeSync, bpm, freezeBeatsPerBar);
    setDigitalDelayTarget(0, straightTargetDelay[0]);
    setDigitalDelayTarget(1, straightTargetDelay[1]);
    tapeDelayL.setTargetValue(straightTargetDelay[0]);
    tapeDelayR.setTargetValue(straightTargetDelay[1]);

    feedbackValue.setTargetValue(feedbackGainForPercentage(
        sequenced(15, raw.feedback)));
    echoOffsetValue.setTargetValue(juce::jlimit(
        0.0f, 1.0f, load(raw.echoOffset) * 0.01f));
    crossValue.setTargetValue(juce::jlimit(
        0.0f, 1.0f, sequenced(16, raw.cross) * 0.01f));
    pingPongValue.setTargetValue(load(raw.pingPong) > 0.5f ? 1.0f : 0.0f);
    ratioStyleValue.setTargetValue(
        selectedDelayStyle == DelayStyleIndex::ratio ? 1.0f : 0.0f);
    spreadValue.setTargetValue(juce::jlimit(
        -1.0f, 1.0f, sequenced(17, raw.spread) * 0.01f));
    duckAmountValue.setTargetValue(juce::jlimit(
        0.0f, 1.0f, sequenced(18, raw.duck) * 0.01f));
    duckAttackCoefficientValue.setTargetValue(
        envelopeCoefficient(sequenced(19, raw.duckAttack), currentSampleRate));
    duckReleaseCoefficientValue.setTargetValue(
        envelopeCoefficient(sequenced(20, raw.duckRelease), currentSampleRate));
    diffusionAmountValue.setTargetValue(
        juce::jlimit(0.0f, 1.0f,
                     sequenced(21, raw.diffusionAmount) * 0.01f));
    diffusionSizeValue.setTargetValue(
        juce::jlimit(0.0f, 1.0f,
                     sequenced(22, raw.diffusionSize) * 0.01f));
    const float modulationAmount = juce::jlimit(
        0.0f, 1.0f, sequenced(23, raw.modulationAmount) * 0.01f);
    modulationAmountValue.setTargetValue(
        modulationAmount * modulationAmount
            * static_cast<float>(currentSampleRate
                                * maximumModulationDelaySeconds));
    modulationRateValue.setTargetValue(
        juce::jlimit(0.02f, 10.0f, sequenced(24, raw.modulationRate)));
    const float pitchShiftSemitones = juce::jlimit(
        -maximumPitchShiftSemitones, maximumPitchShiftSemitones,
        sequenced(25, raw.pitchShift));
    const float pitchDetuneSemitones = juce::jlimit(
        -maximumPitchDetuneSemitones, maximumPitchDetuneSemitones,
        sequenced(26, raw.pitchDetune));
    pitchRatioL.setTargetValue(pitchRatioForSemitones(
        pitchShiftSemitones - pitchDetuneSemitones * 0.5f));
    pitchRatioR.setTargetValue(pitchRatioForSemitones(
        pitchShiftSemitones + pitchDetuneSemitones * 0.5f));
    detuneRatioL.setTargetValue(pitchRatioForSemitones(
        -pitchDetuneSemitones * 0.5f));
    detuneRatioR.setTargetValue(pitchRatioForSemitones(
        pitchDetuneSemitones * 0.5f));
    updateGhostOscillatorIncrements(sequenced(27, raw.ghostShift),
                                    sequenced(28, raw.ghostDetune));
    phaserResonanceValue.setTargetValue(juce::jlimit(
        0.0f, 1.0f, sequenced(29, raw.phaserResonance) * 0.01f));
    phaserStageValue.setTargetValue(juce::jlimit(
        2.0f, 12.0f, sequenced(30, raw.phaserStages)));
    pitchMixValue.setTargetValue(juce::jlimit(
        0.0f, 1.0f, sequenced(31, raw.pitchMix) * 0.01f));
    mixValue.setTargetValue(juce::jlimit(
        0.0f, 1.0f, sequenced(32, raw.mix) * 0.01f));
    outputGainValue.setTargetValue(juce::Decibels::decibelsToGain(
        sequenced(35, raw.output)));
    bypassValue.setTargetValue(load(raw.bypass) > 0.5f ? 1.0f : 0.0f);
    driveValue.setTargetValue(juce::jlimit(
        0.0f, 1.0f, sequenced(36, raw.drive) * 0.01f));

    const std::array<float, delayChannelCount> twinSpeedCodes
    {
        sequenced(afterglow::sequencer::twinTapeSpeed1TargetChoice,
                  raw.twinTapeSpeed1),
        sequenced(afterglow::sequencer::twinTapeSpeed2TargetChoice,
                  raw.twinTapeSpeed2)
    };
    const std::array<float, delayChannelCount> twinAges
    {
        sequenced(afterglow::sequencer::twinTapeAge1TargetChoice,
                  raw.twinTapeAge1) * 0.01f,
        sequenced(afterglow::sequencer::twinTapeAge2TargetChoice,
                  raw.twinTapeAge2) * 0.01f
    };
    const std::array<float, delayChannelCount> twinShines
    {
        sequenced(afterglow::sequencer::twinTapeShine1TargetChoice,
                  raw.twinTapeShine1) * 0.01f,
        sequenced(afterglow::sequencer::twinTapeShine2TargetChoice,
                  raw.twinTapeShine2) * 0.01f
    };
    const std::array<float, delayChannelCount> twinGainsDb
    {
        sequenced(afterglow::sequencer::twinTapeGain1TargetChoice,
                  raw.twinTapeGain1),
        sequenced(afterglow::sequencer::twinTapeGain2TargetChoice,
                  raw.twinTapeGain2)
    };
    for (int head = 0; head < delayChannelCount; ++head)
    {
        const auto index = static_cast<size_t>(head);
        const int speedCode = juce::jlimit(
            0, 5, static_cast<int>(std::lround(twinSpeedCodes[index])));
        const float speedRatio = speedCode == 0 || speedCode == 5 ? 2.0f
                               : speedCode == 2 || speedCode == 3 ? 0.5f
                               : 1.0f;
        const float headAge = juce::jlimit(0.0f, 1.0f, twinAges[index]);
        const float headShine = juce::jlimit(0.0f, 1.0f,
                                             twinShines[index]);
        // SHINE is the head-brightness control.  Keep it independent from
        // AGE so the latter can supply motion, dropout and wear without
        // silently turning a bright tape into a second tone control.
        const float shineCutoff = juce::jmap(
            headShine * headShine, 1800.0f, 20000.0f);
        twinTapeSpeedValue[index].setTargetValue(speedRatio);
        twinTapeReverseValue[index].setTargetValue(
            speedCode <= 2 ? 1.0f : 0.0f);
        twinTapeAgeValue[index].setTargetValue(headAge);
        twinTapeShineCoefficientValue[index].setTargetValue(
            onePoleCoefficient(shineCutoff, currentSampleRate));
        twinTapeGainValue[index].setTargetValue(
            juce::Decibels::decibelsToGain(
                juce::jlimit(-12.0f, 12.0f, twinGainsDb[index])));
    }

    const auto wow = juce::jlimit(
        0.0f, 1.0f, sequenced(38, raw.wow) * 0.01f);
    const auto flutter = juce::jlimit(
        0.0f, 1.0f, sequenced(39, raw.flutter) * 0.01f);
    wowDepthValue.setTargetValue(wow * wow * static_cast<float>(currentSampleRate * 0.010));
    flutterDepthValue.setTargetValue(flutter * flutter * static_cast<float>(currentSampleRate * 0.0015));

    const float lowCutHz = selectedMode == ModeIndex::twinTape
        ? 10.0f : sequenced(33, raw.lowCut);
    const float highCutHz = selectedMode == ModeIndex::twinTape
        ? 20000.0f : sequenced(34, raw.highCut);
    const bool highpassEnabled = lowCutHz > 10.0f;
    const bool lowpassEnabled = highCutHz < 19999.0f;
    lowpassCoefficientValue.setTargetValue(onePoleCoefficient(highCutHz, currentSampleRate));
    highpassCoefficientValue.setTargetValue(onePoleCoefficient(lowCutHz, currentSampleRate));

    const auto age = juce::jlimit(
        0.0f, 1.0f, sequenced(37, raw.age) * 0.01f);
    ageValue.setTargetValue(age);
    const float averageDelayMs = (targetDelay[0] + targetDelay[1])
                               * 500.0f / static_cast<float>(currentSampleRate);
    const float tapeDelayWear = std::sqrt(juce::jlimit(0.0f, 1.0f,
                                                       averageDelayMs / 2000.0f));
    const float tapeWear = juce::jlimit(0.0f, 1.0f, age * 0.80f + tapeDelayWear * 0.20f);
    const auto tapeLowpassHz = juce::jmap(tapeWear, 12500.0f, 3200.0f);
    const auto tapeHighpassHz = juce::jmap(age, 35.0f, 180.0f);
    const float tapeIIWear = juce::jlimit(
        0.0f, 1.0f, age * 0.72f + tapeDelayWear * 0.18f);
    const auto tapeIILowpassHz = juce::jmap(
        tapeIIWear, 15500.0f, 3600.0f);
    const auto tapeIIHighpassHz = juce::jmap(age, 25.0f, 145.0f);
    const float colourWear = age * age * (3.0f - 2.0f * age);
    const auto colourLowpassHz = juce::jmap(
        colourWear, 20000.0f, 6200.0f);
    const auto colourHighpassHz = juce::jmap(
        colourWear, 10.0f, 90.0f);
    const float chromeTapeWear = juce::jlimit(
        0.0f, 1.0f, age * 0.90f + tapeDelayWear * 0.10f);
    const auto chromeTapeLowpassHz = juce::jmap(
        chromeTapeWear, 19000.0f, 3800.0f);
    const auto chromeTapeHighpassHz = juce::jmap(age, 20.0f, 160.0f);
    const auto hifiLowpassHz = juce::jmap(age, 19500.0f, 11500.0f);
    const auto hifiHighpassHz = juce::jmap(age, 18.0f, 65.0f);
    const auto ghostLowpassHz = juce::jmap(age, 17000.0f, 8500.0f);
    const auto ghostHighpassHz = juce::jmap(age, 25.0f, 120.0f);
    const float lofiWear = 0.30f + age * 0.70f;
    const auto lofiLowpassHz = juce::jmap(lofiWear, 9000.0f, 2400.0f);
    const auto lofiHighpassHz = juce::jmap(lofiWear, 45.0f, 170.0f);
    const auto crystalAgeLowpassHz = juce::jmap(age * age, 20000.0f, 4200.0f);
    tapeLowpassCoefficientValue.setTargetValue(onePoleCoefficient(tapeLowpassHz, currentSampleRate));
    tapeHighpassCoefficientValue.setTargetValue(onePoleCoefficient(tapeHighpassHz, currentSampleRate));
    tapeIILowpassCoefficientValue.setTargetValue(
        onePoleCoefficient(tapeIILowpassHz, currentSampleRate));
    tapeIIHighpassCoefficientValue.setTargetValue(
        onePoleCoefficient(tapeIIHighpassHz, currentSampleRate));
    colourLowpassCoefficientValue.setTargetValue(
        onePoleCoefficient(colourLowpassHz, currentSampleRate));
    colourHighpassCoefficientValue.setTargetValue(
        onePoleCoefficient(colourHighpassHz, currentSampleRate));
    chromeTapeLowpassCoefficientValue.setTargetValue(
        onePoleCoefficient(chromeTapeLowpassHz, currentSampleRate));
    chromeTapeHighpassCoefficientValue.setTargetValue(
        onePoleCoefficient(chromeTapeHighpassHz, currentSampleRate));
    hifiLowpassCoefficientValue.setTargetValue(onePoleCoefficient(hifiLowpassHz, currentSampleRate));
    hifiHighpassCoefficientValue.setTargetValue(onePoleCoefficient(hifiHighpassHz, currentSampleRate));
    ghostLowpassCoefficientValue.setTargetValue(onePoleCoefficient(ghostLowpassHz, currentSampleRate));
    ghostHighpassCoefficientValue.setTargetValue(onePoleCoefficient(ghostHighpassHz, currentSampleRate));
    lofiLowpassCoefficientValue.setTargetValue(onePoleCoefficient(lofiLowpassHz, currentSampleRate));
    lofiHighpassCoefficientValue.setTargetValue(onePoleCoefficient(lofiHighpassHz, currentSampleRate));
    crystalAgeLowpassCoefficientValue.setTargetValue(
        onePoleCoefficient(crystalAgeLowpassHz, currentSampleRate));

    for (int channel = 0; channel < delayChannelCount; ++channel)
    {
        const auto index = static_cast<size_t>(channel);
        const float delayMs = targetDelay[index] * 1000.0f / static_cast<float>(currentSampleRate);
        const float delayWear = std::sqrt(juce::jlimit(0.0f, 1.0f, delayMs / 2000.0f));
        const float bbdWear = juce::jlimit(0.0f, 1.0f,
                                           0.18f + age * 0.62f + delayWear * 0.20f);
        const float bbdLowpassHz = juce::jmap(bbdWear, 11000.0f, 2200.0f);
        const float bbdHighpassHz = juce::jmap(age, 35.0f, 180.0f);
        const float analogWear = juce::jlimit(
            0.0f, 1.0f, 0.08f + age * 0.55f + delayWear * 0.15f);
        const float analogLowpassHz = juce::jmap(
            analogWear, 19000.0f, 4400.0f);
        const float analogHighpassHz = juce::jmap(age, 25.0f, 120.0f);
        bbdLowpassCoefficientValue[index].setTargetValue(
            onePoleCoefficient(bbdLowpassHz, currentSampleRate));
        bbdHighpassCoefficientValue[index].setTargetValue(
            onePoleCoefficient(bbdHighpassHz, currentSampleRate));
        analogLowpassCoefficientValue[index].setTargetValue(
            onePoleCoefficient(analogLowpassHz, currentSampleRate));
        analogHighpassCoefficientValue[index].setTargetValue(
            onePoleCoefficient(analogHighpassHz, currentSampleRate));
    }

    if (selectedMode != currentMode)
    {
        if (selectedMode == 0)
        {
            digitalTriangleState.fill(0.0f);
            multiTapDigitalTriangleState = {};
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                auto& state = digitalDelay[static_cast<size_t>(channel)];
                state.previousDelaySamples = straightTargetDelay[static_cast<size_t>(channel)];
                state.targetDelaySamples = straightTargetDelay[static_cast<size_t>(channel)];
                state.requestedDelaySamples = straightTargetDelay[static_cast<size_t>(channel)];
                state.crossfade = 1.0f;
            }
        }
        else if (selectedMode == 1)
        {
            tapeLowpassState.fill(0.0f);
            tapeLowpassState2.fill(0.0f);
            tapeHighpassState.fill(0.0f);
            tapeHighpassInput.fill(0.0f);
        }
        else if (selectedMode == 2)
        {
            bbdLowpassState.fill(0.0f);
            bbdLowpassState2.fill(0.0f);
            bbdHighpassState.fill(0.0f);
            bbdHighpassInput.fill(0.0f);
        }
        else if (selectedMode == 3)
        {
            hifiLowpassState.fill(0.0f);
            hifiHighpassState.fill(0.0f);
            hifiHighpassInput.fill(0.0f);
        }
        else if (selectedMode == 4)
        {
            resetGhostState();
        }
        else if (selectedMode == 5)
        {
            pitchPhase = { 0.0f, 0.0f };
            multiTapPitchPhase = {};
        }
        else if (selectedMode == 6)
        {
            reversePitchPhase = { 0.0f, 0.0f };
            multiTapReversePitchPhase = {};
        }
        else if (selectedMode == 7)
        {
            resetLoFiState();
        }
        else if (selectedMode == 8)
        {
            resetCrystalState();
        }
        else if (selectedMode == 9)
        {
            resetPhaserState();
        }
        else if (selectedMode == 10)
        {
            lushPitchShiftPhase = { 0.0f, 0.0f };
            lushPitchDetunePhase = { 0.25f, 0.75f };
            lushPitchShimmerPhase = { 0.50f, 0.00f };
            multiTapLushShiftPhase = {};
            multiTapLushShimmerPhase = {{
                { 0.50f, 0.00f }, { 0.50f, 0.00f },
                { 0.50f, 0.00f }, { 0.50f, 0.00f }
            }};
            multiTapLushDetunePhase = {{
                { 0.25f, 0.75f }, { 0.25f, 0.75f },
                { 0.25f, 0.75f }, { 0.25f, 0.75f }
            }};
        }
        else if (selectedMode == 11)
        {
            chromeTapeLowpassState.fill(0.0f);
            chromeTapeLowpassState2.fill(0.0f);
            chromeTapeHighpassState.fill(0.0f);
            chromeTapeHighpassInput.fill(0.0f);
        }
        else if (selectedMode == 12)
        {
            analogLowpassState.fill(0.0f);
            analogLowpassState2.fill(0.0f);
            analogHighpassState.fill(0.0f);
            analogHighpassInput.fill(0.0f);
        }
        else if (selectedMode == ModeIndex::tapeII)
        {
            resetTapeIIState();
        }
        else if (selectedMode == ModeIndex::colour)
        {
            resetColourState();
        }
        else if (selectedMode == ModeIndex::twinTape)
        {
            resetTwinTapeState();
        }
        else if (selectedMode == ModeIndex::grain)
        {
            grainPhase = { 0.0f, 0.25f };
            multiTapGrainPhase = {{
                { 0.00f, 0.25f }, { 0.19f, 0.44f },
                { 0.38f, 0.63f }, { 0.57f, 0.82f }
            }};
            grainMotionPhase = 0.0;
        }
        else if (selectedMode >= ModeIndex::chaos
                 && selectedMode <= ModeIndex::reverseForward)
        {
            if (currentMode < ModeIndex::chaos)
                resetGranularModeState();
            else if (selectedMode == ModeIndex::chaos)
            {
                chaosPhase.fill(0.0f);
                multiTapChaosPhase = {};
            }
            else if (selectedMode == ModeIndex::pureReverse)
            {
                pureReversePhase.fill(0.0f);
                multiTapPureReversePhase = {};
            }
            else if (selectedMode == ModeIndex::reverseChaos)
            {
                reverseChaosPhase.fill(0.0f);
                multiTapReverseChaosPhase = {};
            }
            else if (selectedMode == ModeIndex::reverseForward)
            {
                reverseForwardPhase.fill(0.0f);
                multiTapReverseForwardPhase = {};
                for (auto& path : reverseForwardLowpassState)
                    path.fill(0.0f);
                for (auto& path : reverseForwardHighpassState)
                    path.fill(0.0f);
                for (auto& path : reverseForwardHighpassInput)
                    path.fill(0.0f);
            }
        }
        currentMode = selectedMode;
    }
    digitalModeBlend.setTargetValue(selectedMode == 0 ? 1.0f : 0.0f);
    tapeModeBlend.setTargetValue(selectedMode == 1 ? 1.0f : 0.0f);
    bbdModeBlend.setTargetValue(selectedMode == 2 ? 1.0f : 0.0f);
    hifiModeBlend.setTargetValue(selectedMode == 3 ? 1.0f : 0.0f);
    ghostModeBlend.setTargetValue(selectedMode == 4 ? 1.0f : 0.0f);
    pitchModeBlend.setTargetValue(selectedMode == 5 ? 1.0f : 0.0f);
    reversePitchModeBlend.setTargetValue(selectedMode == 6 ? 1.0f : 0.0f);
    lofiModeBlend.setTargetValue(selectedMode == 7 ? 1.0f : 0.0f);
    crystalModeBlend.setTargetValue(selectedMode == 8 ? 1.0f : 0.0f);
    phaserModeBlend.setTargetValue(selectedMode == 9 ? 1.0f : 0.0f);
    lushPitchModeBlend.setTargetValue(selectedMode == 10 ? 1.0f : 0.0f);
    chromeTapeModeBlend.setTargetValue(selectedMode == 11 ? 1.0f : 0.0f);
    analogModeBlend.setTargetValue(selectedMode == 12 ? 1.0f : 0.0f);
    chaosModeBlend.setTargetValue(selectedMode == ModeIndex::chaos ? 1.0f : 0.0f);
    pureReverseModeBlend.setTargetValue(selectedMode == ModeIndex::pureReverse ? 1.0f : 0.0f);
    reverseChaosModeBlend.setTargetValue(selectedMode == ModeIndex::reverseChaos ? 1.0f : 0.0f);
    reverseForwardModeBlend.setTargetValue(selectedMode == ModeIndex::reverseForward ? 1.0f : 0.0f);
    tapeIIModeBlend.setTargetValue(selectedMode == ModeIndex::tapeII ? 1.0f : 0.0f);
    colourModeBlend.setTargetValue(selectedMode == ModeIndex::colour ? 1.0f : 0.0f);
    twinTapeModeBlend.setTargetValue(
        selectedMode == ModeIndex::twinTape ? 1.0f : 0.0f);
    grainModeBlend.setTargetValue(
        selectedMode == ModeIndex::grain ? 1.0f : 0.0f);

    const float averageTapDelayMs = [&targetTapDelay, this]
    {
        float total = 0.0f;
        for (const float delaySamples : targetTapDelay)
            total += delaySamples * 1000.0f
                   / static_cast<float>(currentSampleRate);
        return total / static_cast<float>(multiTapCount);
    }();
    const float multiTapDelayWear = std::sqrt(juce::jlimit(
        0.0f, 1.0f, averageTapDelayMs / 2000.0f));
    float multiTapLowpassHz = 20000.0f;
    float multiTapHighpassHz = 20.0f;
    float multiTapHeadroom = 8.0f;
    switch (selectedMode)
    {
        case 1:
        {
            const float wear = juce::jlimit(
                0.0f, 1.0f, age * 0.80f + multiTapDelayWear * 0.20f);
            multiTapLowpassHz = juce::jmap(wear, 12500.0f, 3200.0f);
            multiTapHighpassHz = juce::jmap(age, 35.0f, 180.0f);
            multiTapHeadroom = juce::jmap(age, 1.35f, 0.75f);
            break;
        }
        case 2:
        {
            const float wear = juce::jlimit(
                0.0f, 1.0f,
                0.18f + age * 0.62f + multiTapDelayWear * 0.20f);
            multiTapLowpassHz = juce::jmap(wear, 11000.0f, 2200.0f);
            multiTapHighpassHz = juce::jmap(age, 35.0f, 180.0f);
            multiTapHeadroom = 1.40f;
            break;
        }
        case 3:
            multiTapLowpassHz = hifiLowpassHz;
            multiTapHighpassHz = hifiHighpassHz;
            multiTapHeadroom = juce::jmap(age, 1.80f, 1.15f);
            break;
        case 4:
            multiTapLowpassHz = ghostLowpassHz;
            multiTapHighpassHz = ghostHighpassHz;
            multiTapHeadroom = juce::jmap(age, 1.60f, 0.95f);
            break;
        case 7:
            multiTapLowpassHz = lofiLowpassHz;
            multiTapHighpassHz = lofiHighpassHz;
            multiTapHeadroom = 1.15f;
            break;
        case 11:
            multiTapLowpassHz = chromeTapeLowpassHz;
            multiTapHighpassHz = chromeTapeHighpassHz;
            multiTapHeadroom = juce::jmap(age, 2.40f, 0.90f);
            break;
        case 12:
        {
            const float wear = juce::jlimit(
                0.0f, 1.0f,
                0.08f + age * 0.55f + multiTapDelayWear * 0.15f);
            multiTapLowpassHz = juce::jmap(wear, 19000.0f, 4400.0f);
            multiTapHighpassHz = juce::jmap(age, 25.0f, 120.0f);
            multiTapHeadroom = juce::jmap(age, 1.90f, 1.15f);
            break;
        }
        case ModeIndex::tapeII:
        {
            const float wear = juce::jlimit(
                0.0f, 1.0f,
                age * 0.72f + multiTapDelayWear * 0.18f);
            multiTapLowpassHz = juce::jmap(wear, 15500.0f, 3600.0f);
            multiTapHighpassHz = juce::jmap(age, 25.0f, 145.0f);
            multiTapHeadroom = juce::jmap(age, 1.80f, 0.90f);
            break;
        }
        case ModeIndex::colour:
            multiTapLowpassHz = colourLowpassHz;
            multiTapHighpassHz = colourHighpassHz;
            multiTapHeadroom = juce::jmap(age, 8.0f, 2.2f);
            break;
        default:
            break;
    }
    multiTapLowpassCoefficientValue.setTargetValue(
        onePoleCoefficient(multiTapLowpassHz, currentSampleRate));
    multiTapHighpassCoefficientValue.setTargetValue(
        onePoleCoefficient(multiTapHighpassHz, currentSampleRate));
    multiTapHeadroomValue.setTargetValue(multiTapHeadroom);

    const double wowIncrement = juce::MathConstants<double>::twoPi * 0.33 / currentSampleRate;
    const double flutterIncrement = juce::MathConstants<double>::twoPi * 5.2 / currentSampleRate;
    const float sampleRateFloat = static_cast<float>(currentSampleRate);
    const std::array<float, delayChannelCount> tapeDriftScale
    {
        0.65f + 0.70f * std::sqrt(juce::jlimit(0.0f, 1.0f, leftMs / 2000.0f)),
        0.65f + 0.70f * std::sqrt(juce::jlimit(0.0f, 1.0f, rightMs / 2000.0f))
    };
    const float tapeBaseWowDepth = sampleRateFloat * 0.00018f;
    const float tapeBaseFlutterDepth = sampleRateFloat * 0.000030f;
    const float tapeIIBaseWowDepth = sampleRateFloat * 0.00011f;
    const float tapeIIBaseFlutterDepth = sampleRateFloat * 0.000018f;
    const float chromeTapeBaseWowDepth = sampleRateFloat * 0.000050f;
    const float chromeTapeBaseFlutterDepth = sampleRateFloat * 0.000008f;
    const float bbdBaseWowDepth = sampleRateFloat * 0.000070f;
    const float bbdBaseFlutterDepth = sampleRateFloat * 0.000018f;
    const float analogBaseWowDepth = sampleRateFloat * 0.000050f;
    const float analogBaseFlutterDepth = sampleRateFloat * 0.000012f;
    const float hifiBaseWowDepth = sampleRateFloat * 0.000035f;
    const float hifiBaseFlutterDepth = sampleRateFloat * 0.000008f;
    const float ghostBaseWowDepth = sampleRateFloat * 0.000050f;
    const float ghostBaseFlutterDepth = sampleRateFloat * 0.000012f;
    const float lofiBaseWowDepth = sampleRateFloat * 0.00045f;
    const float lofiBaseFlutterDepth = sampleRateFloat * 0.00010f;
    const float digitalModulationFloor = juce::jmax(
        1.0f, sampleRateFloat * 0.00025f);
    const float roundedTriangleSmoothingCoefficient = onePoleCoefficient(
        180.0f, currentSampleRate);
    float* output[delayChannelCount]
    {
        buffer.getWritePointer(0),
        activeChannelCount > 1 ? buffer.getWritePointer(1) : nullptr
    };
    const int selectedDistortionType = juce::jlimit(
        0, distortionTypeCount - 1,
        static_cast<int>(std::lround(load(raw.distortionType))));
    if (selectedDistortionType != currentDistortionType)
    {
        previousDistortionType = currentDistortionType;
        currentDistortionType = selectedDistortionType;
        distortionTypeCrossfade.reset(currentSampleRate, smoothingSeconds);
        distortionTypeCrossfade.setCurrentAndTargetValue(0.0f);
        distortionTypeCrossfade.setTargetValue(1.0f);
    }

    // AGE normally remains settled for an entire block.  Computing exp2 for
    // the floating converter on every sample is only necessary while AGE is
    // actually moving; otherwise reuse the mathematically identical value.
    const bool ageIsSmoothing = ageValue.isSmoothing();
    const float settledConverterLevels = ageIsSmoothing
        ? 1.0f : floatingConverterLevels(ageValue.getCurrentValue());
    const float sequencerGateSmoothingCoefficient = 1.0f
        - std::exp(-1.0f / static_cast<float>(
            juce::jmax(1.0, currentSampleRate * 0.0015)));

    for (int sample = 0; sample < sampleCount; ++sample)
    {
        const float inputL = sanitiseSample(output[0][sample], 64.0f);
        const float inputR = activeChannelCount > 1
                           ? sanitiseSample(output[1][sample], 64.0f)
                           : inputL;
        const float normalFeedback = feedbackValue.getNextValue();
        const float feedback = normalFeedback;
        const float spread = spreadValue.getNextValue();

        const float duckAmount = duckAmountValue.getNextValue();
        const float duckAttackCoefficient = duckAttackCoefficientValue.getNextValue();
        const float duckReleaseCoefficient = duckReleaseCoefficientValue.getNextValue();
        const float duckDetector = juce::jmax(std::abs(inputL), std::abs(inputR));
        const float duckCoefficient = duckDetector > duckEnvelope
                                    ? duckAttackCoefficient
                                    : duckReleaseCoefficient;
        duckEnvelope = duckCoefficient * duckEnvelope
                     + (1.0f - duckCoefficient) * duckDetector;
        duckEnvelope = juce::jlimit(0.0f, 4.0f,
                                    sanitiseSample(duckEnvelope, 4.0f));
        const float duckActivity = juce::jlimit(0.0f, 1.0f, duckEnvelope * 4.0f);
        const float duckGain = juce::jlimit(0.0f, 1.0f,
                                            1.0f - duckAmount * duckActivity);

        const auto driveAmount = driveValue.getNextValue();
        const float distortionCrossfade = distortionTypeCrossfade.getNextValue();
        float delayInputL = processDistortionType(
            inputL, driveAmount, 0, currentDistortionType);
        float delayInputR = processDistortionType(
            inputR, driveAmount, 1, currentDistortionType);
        if (previousDistortionType != currentDistortionType
            && distortionCrossfade < 1.0f)
        {
            const float previousL = processDistortionType(
                inputL, driveAmount, 0, previousDistortionType);
            const float previousR = processDistortionType(
                inputR, driveAmount, 1, previousDistortionType);
            delayInputL = previousL
                + (delayInputL - previousL) * distortionCrossfade;
            delayInputR = previousR
                + (delayInputR - previousR) * distortionCrossfade;
        }

        float sequencerGateTarget = 1.0f;
        if (sequenceActive || (onceBlockRunning && onceMode))
        {
            const double gatePhase = sequenceGatePhaseAtBlockStart
                + static_cast<double>(sample) * phaseIncrement;
            const bool gateActive = ! onceMode
                || (gatePhase >= 0.0 && gatePhase < onceLength);
            if (gateActive)
            {
                const auto gatePosition = afterglow::sequencer::positionForPhase(
                    gatePhase, onceLength, sequenceDirection);
                const int gateStep = firstSequenceStep + gatePosition.current;
                sequencerGateTarget = afterglow::sequencer::gateStepTarget(
                    sequenceGateModes[static_cast<size_t>(gateStep)],
                    gatePosition.fraction, sequenceGateShortLength,
                    sequenceGateLongLength);
            }
        }
        sequencerGateGain += sequencerGateSmoothingCoefficient
            * (sequencerGateTarget - sequencerGateGain);
        sequencerGateGain = juce::jlimit(
            0.0f, 1.0f, sequencerGateGain);
        if (sequenceGateMode == 0)
        {
            delayInputL *= sequencerGateGain;
            delayInputR *= sequencerGateGain;
        }

        const float multiTapAmount = multiTapBlend.getNextValue();
        const float stereoTimingAmount = 1.0f - multiTapAmount;
        const float pingPong = pingPongValue.getNextValue()
                             * stereoTimingAmount;
        const float ratioStyle = ratioStyleValue.getNextValue()
                               * stereoTimingAmount;
        const float pingPongInput = 0.5f * (delayInputL + delayInputR);
        delayInputL += pingPong * (pingPongInput - delayInputL);
        delayInputR *= 1.0f - pingPong;

        const float digitalAmount = digitalModeBlend.getNextValue();
        const float tapeAmount = tapeModeBlend.getNextValue();
        const float bbdAmount = bbdModeBlend.getNextValue();
        const float hifiAmount = hifiModeBlend.getNextValue();
        const float ghostAmount = ghostModeBlend.getNextValue();
        const float pitchAmount = pitchModeBlend.getNextValue();
        const float reversePitchAmount = reversePitchModeBlend.getNextValue();
        const float lofiAmount = lofiModeBlend.getNextValue();
        const float crystalAmount = crystalModeBlend.getNextValue();
        const float phaserAmount = phaserModeBlend.getNextValue();
        const float lushPitchAmount = lushPitchModeBlend.getNextValue();
        const float chromeTapeAmount = chromeTapeModeBlend.getNextValue();
        const float analogAmount = analogModeBlend.getNextValue();
        const float chaosAmount = chaosModeBlend.getNextValue();
        const float pureReverseAmount = pureReverseModeBlend.getNextValue();
        const float reverseChaosAmount = reverseChaosModeBlend.getNextValue();
        const float reverseForwardAmount = reverseForwardModeBlend.getNextValue();
        const float tapeIIAmount = tapeIIModeBlend.getNextValue();
        const float colourAmount = colourModeBlend.getNextValue();
        const float twinTapeAmount = twinTapeModeBlend.getNextValue();
        const float grainAmount = grainModeBlend.getNextValue();
        const float pitchRatioLeft = pitchRatioL.getNextValue();
        const float pitchRatioRight = pitchRatioR.getNextValue();
        const float detuneRatioLeft = detuneRatioL.getNextValue();
        const float detuneRatioRight = detuneRatioR.getNextValue();
        const float phaserResonance = phaserResonanceValue.getNextValue();
        const float phaserStages = phaserStageValue.getNextValue();
        const float pitchMix = pitchMixValue.getNextValue();
        const float ageForSample = ageValue.getNextValue();
        const bool converterActive = digitalAmount > 0.0001f
                                  || pitchAmount > 0.0001f
                                  || grainAmount > 0.0001f
                                  || reversePitchAmount > 0.0001f;
        const float converterLevels = converterActive
            ? (ageIsSmoothing ? floatingConverterLevels(ageForSample)
                              : settledConverterLevels)
            : 1.0f;
        const float lofiWearForSample = 0.30f + ageForSample * 0.70f;
        const float wowDepth = wowDepthValue.getNextValue();
        const float flutterDepth = flutterDepthValue.getNextValue();
        const float modulationDepth = modulationAmountValue.getNextValue();
        const float modulationRate = modulationRateValue.getNextValue();
        const float echoOffsetScale = 1.0f
                                    + echoOffsetValue.getNextValue();
        float grainWindowSamples = 0.0f;
        float grainModulation = 0.0f;
        float grainScatterSamples = 0.0f;
        if (grainAmount > 0.0001f)
        {
            grainWindowSamples = sampleRateFloat * juce::jmap(
                ageForSample, 0.105f, 0.018f);
            grainModulation = std::sqrt(juce::jlimit(
                0.0f, 1.0f,
                modulationDepth
                    / juce::jmax(1.0f, sampleRateFloat
                        * maximumModulationDelaySeconds)));
            grainScatterSamples = juce::jmin(
                grainWindowSamples * 0.45f,
                sampleRateFloat
                    * (0.00035f
                        + ageForSample * ageForSample * 0.0045f)
                    + grainModulation * sampleRateFloat * 0.0060f);
        }
        std::array<float, delayChannelCount> chaosDelayScale { 1.0f, 1.0f };
        std::array<float, delayChannelCount> chaosPitchRatio { 1.0f, 1.0f };
        if (chaosAmount > 0.0001f || reverseChaosAmount > 0.0001f)
        {
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float timeMotion = nextRandomModulation(
                    chaosTimeModulation[index],
                    0.42f + modulationRate
                        * (channel == 0 ? 0.29f : 0.34f));
                const float pitchMotion = nextRandomModulation(
                    chaosPitchModulation[index],
                    0.63f + modulationRate
                        * (channel == 0 ? 0.41f : 0.37f));
                chaosDelayScale[index] = juce::jlimit(
                    0.58f, 1.42f, 1.0f + timeMotion * 0.34f);
                const float semitones = juce::jlimit(
                    -9.0f, 9.0f, pitchMotion * 7.0f + timeMotion * 2.0f);
                chaosPitchRatio[index] = pitchRatioForSemitones(semitones);
            }
        }
        // This is the continuous effective Time position for the current
        // sample. Every secondary delay calculation must follow it rather
        // than the block-rate parameter target, otherwise mouse updates can
        // jump modulation depth or diffusion taps and create broadband ticks.
        const std::array<float, delayChannelCount> tapeDelaySamples
        {
            tapeDelayL.getNextValue(), tapeDelayR.getNextValue()
        };
        std::array<float, delayChannelCount> globalModulation {};
        std::array<float, delayChannelCount> modulationWave {};
        std::array<float, delayChannelCount> digitalModulation {};
        std::array<float, delayChannelCount> digitalModulationWave {};
        const double modulationPhaseTurns = modulationPhase
            / juce::MathConstants<double>::twoPi;
        if (modulationDepth > 0.0001f)
        {
            // A fixed 35 ms range is useful for long delays but turns a 1 ms
            // flange into a wide chorus.  Scale the physical excursion with
            // delay time, reaching the established 35 ms maximum at 250 ms.
            // Centred sine users are additionally kept above the read floor.
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                double phase = modulationPhaseTurns
                    + modulationPhaseOffsetTurns(selectedDelayStyle, channel);
                phase -= std::floor(phase);

                modulationWave[index] = static_cast<float>(std::sin(
                    juce::MathConstants<double>::twoPi * phase));
                const float requestedDepth = modulationDepthForDelay(
                    modulationDepth, tapeDelaySamples[index], sampleRateFloat);
                const float centredDepth = juce::jmin(
                    requestedDepth,
                    juce::jmax(0.0f,
                               tapeDelaySamples[index]
                                   - digitalModulationFloor));
                globalModulation[index] = modulationWave[index]
                                        * centredDepth;

                const float triangleTarget = 1.0f - 4.0f
                    * std::abs(static_cast<float>(phase) - 0.5f);
                digitalTriangleState[index] =
                    (1.0f - roundedTriangleSmoothingCoefficient) * triangleTarget
                    + roundedTriangleSmoothingCoefficient
                        * digitalTriangleState[index];
                digitalModulationWave[index] = digitalTriangleState[index];

                const float maximumCentredDepth = juce::jmax(
                    0.0f, tapeDelaySamples[index]
                              - digitalModulationFloor);
                const float forwardBias = juce::jmax(
                    0.0f, requestedDepth - maximumCentredDepth);
                digitalModulation[index] = forwardBias
                    + digitalModulationWave[index] * requestedDepth;
            }

            modulationPhase += juce::MathConstants<double>::twoPi
                             * static_cast<double>(modulationRate)
                             / currentSampleRate;
            if (modulationPhase >= juce::MathConstants<double>::twoPi)
                modulationPhase -= juce::MathConstants<double>::twoPi;
        }
        float wowSine = 0.0f;
        std::array<float, delayChannelCount> flutterSine {};
        const float analogueAmount = tapeAmount + bbdAmount + hifiAmount
                                   + ghostAmount + lofiAmount + chromeTapeAmount
                                   + analogAmount + tapeIIAmount;
        if (wowDepth > 0.0001f || flutterDepth > 0.0001f || analogueAmount > 0.0001f)
        {
            wowSine = static_cast<float>(std::sin(wowPhase));
            flutterSine[0] = static_cast<float>(std::sin(flutterPhase));
            flutterSine[1] = static_cast<float>(std::sin(flutterPhase + 0.65));

            wowPhase += wowIncrement;
            flutterPhase += flutterIncrement;
            if (wowPhase >= juce::MathConstants<double>::twoPi)
                wowPhase -= juce::MathConstants<double>::twoPi;
            if (flutterPhase >= juce::MathConstants<double>::twoPi)
                flutterPhase -= juce::MathConstants<double>::twoPi;
        }

        const std::array<float, delayChannelCount> userModulation
        {
            globalModulation[0] + wowSine * wowDepth + flutterSine[0] * flutterDepth,
            globalModulation[1] + wowSine * wowDepth + flutterSine[1] * flutterDepth
        };
        digitalModulation[0] += wowSine * wowDepth
                              + flutterSine[0] * flutterDepth;
        digitalModulation[1] += wowSine * wowDepth
                              + flutterSine[1] * flutterDepth;
        std::array<float, delayChannelCount> crystalModulation {};
        if (crystalAmount > 0.0001f)
        {
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                double phase = crystalPhase
                    + modulationPhaseOffsetTurns(selectedDelayStyle, channel);
                phase -= std::floor(phase);
                const float triangleTarget = 1.0f - 4.0f
                    * std::abs(static_cast<float>(phase) - 0.5f);
                crystalTriangleState[index] =
                    (1.0f - roundedTriangleSmoothingCoefficient) * triangleTarget
                    + roundedTriangleSmoothingCoefficient * crystalTriangleState[index];
                const float requestedDepth = modulationDepthForDelay(
                    modulationDepth, tapeDelaySamples[index], sampleRateFloat);
                const float maximumCentredDepth = juce::jmax(
                    0.0f, tapeDelaySamples[index]
                              - digitalModulationFloor);
                const float forwardBias = juce::jmax(
                    0.0f, requestedDepth - maximumCentredDepth);
                crystalModulation[index] = forwardBias
                                        + crystalTriangleState[index]
                                            * requestedDepth
                                        + wowSine * wowDepth
                                        + flutterSine[index] * flutterDepth;
            }

            crystalPhase += static_cast<double>(modulationRate) / currentSampleRate;
            if (crystalPhase >= 1.0)
                crystalPhase -= 1.0;
        }
        std::array<float, delayChannelCount> tapeModulation {};
        std::array<float, delayChannelCount> tapeIIModulation {};
        std::array<float, delayChannelCount> chromeTapeModulation {};
        std::array<float, delayChannelCount> bbdModulation {};
        std::array<float, delayChannelCount> analogModulation {};
        std::array<float, delayChannelCount> hifiModulation {};
        std::array<float, delayChannelCount> ghostModulation {};
        std::array<float, delayChannelCount> lofiModulation {};
        std::array<float, delayChannelCount> lofiSlowMotion {};
        std::array<float, delayChannelCount> lofiScrapeMotion {};
        for (int channel = 0; channel < delayChannelCount; ++channel)
        {
            const auto index = static_cast<size_t>(channel);
            tapeModulation[index] = userModulation[index]
                                  + wowSine * tapeBaseWowDepth * tapeDriftScale[index]
                                  + flutterSine[index] * tapeBaseFlutterDepth;
            tapeIIModulation[index] = userModulation[index]
                                    + wowSine * tapeIIBaseWowDepth
                                        * tapeDriftScale[index]
                                    + flutterSine[index]
                                        * tapeIIBaseFlutterDepth;
            chromeTapeModulation[index] = userModulation[index]
                                        + wowSine * chromeTapeBaseWowDepth
                                        + flutterSine[index]
                                            * chromeTapeBaseFlutterDepth;
            bbdModulation[index] = userModulation[index]
                                 + wowSine * bbdBaseWowDepth
                                 + flutterSine[index] * bbdBaseFlutterDepth;
            analogModulation[index] = userModulation[index]
                                    + wowSine * analogBaseWowDepth
                                    + flutterSine[index]
                                        * analogBaseFlutterDepth;
            hifiModulation[index] = userModulation[index]
                                  + wowSine * hifiBaseWowDepth
                                  + flutterSine[index] * hifiBaseFlutterDepth;
            ghostModulation[index] = userModulation[index]
                                   + wowSine * ghostBaseWowDepth
                                   + flutterSine[index] * ghostBaseFlutterDepth;

            if (lofiAmount > 0.0001f)
            {
                const float slowRate = modulationRate * (channel == 0 ? 0.91f : 1.09f);
                const float scrapeRate = 600.0f + ageForSample * 5400.0f
                                       + static_cast<float>(channel) * 173.0f;
                const float slowRandom = nextRandomModulation(
                    lofiSlowModulation[index], slowRate);
                const float scrapeRandom = nextRandomModulation(
                    lofiScrapeModulation[index], scrapeRate);
                const float slowDepth = juce::jmin(
                    tapeDelaySamples[index] * 0.35f,
                    modulationDepth * 3.2f + sampleRateFloat * 0.00055f);
                const float scrapeDepth = juce::jmin(
                    tapeDelaySamples[index] * 0.08f,
                    sampleRateFloat * (0.000015f
                        + lofiWearForSample * lofiWearForSample * 0.00025f));
                lofiSlowMotion[index] = slowRandom;
                lofiScrapeMotion[index] = scrapeRandom;
                lofiModulation[index] = wowSine * (wowDepth + lofiBaseWowDepth)
                                      + flutterSine[index]
                                        * (flutterDepth + lofiBaseFlutterDepth)
                                      + slowRandom * slowDepth
                                      + scrapeRandom * scrapeDepth;
            }
        }
        std::array<float, delayChannelCount> digitalWet {};
        std::array<float, delayChannelCount> tapeWet {};
        std::array<float, delayChannelCount> tapeIIWet {};
        std::array<float, delayChannelCount> colourWet {};
        std::array<float, delayChannelCount> twinTapeWet {};
        std::array<float, delayChannelCount> bbdWet {};
        std::array<float, delayChannelCount> analogWet {};
        std::array<float, delayChannelCount> hifiWet {};
        std::array<float, delayChannelCount> ghostWet {};
        std::array<float, delayChannelCount> pitchWet {};
        std::array<float, delayChannelCount> grainWet {};
        std::array<float, delayChannelCount> reversePitchWet {};
        std::array<float, delayChannelCount> lofiWet {};
        std::array<float, delayChannelCount> crystalWet {};
        std::array<float, delayChannelCount> phaserWet {};
        std::array<float, delayChannelCount> lushPitchWet {};
        std::array<float, delayChannelCount> chromeTapeWet {};
        std::array<float, delayChannelCount> chaosWet {};
        std::array<float, delayChannelCount> pureReverseWet {};
        std::array<float, delayChannelCount> reverseChaosWet {};
        std::array<float, delayChannelCount> reverseForwardWet {};
        std::array<float, delayChannelCount> reverseForwardLoopWet {};

        if (digitalAmount > 0.0001f)
        {
            digitalWet[0] = quantiseFloatingConverter(
                readDigitalDelay(0, digitalModulation[0]), converterLevels);
            digitalWet[1] = quantiseFloatingConverter(
                readDigitalDelay(1, digitalModulation[1]), converterLevels);
        }

        if (crystalAmount > 0.0001f)
        {
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float delayed = readDelaySample(
                    channel, tapeDelaySamples[index] + crystalModulation[index]);
                crystalWet[index] = applyFeedbackSaturation(delayed, 3.5f);
            }
        }

        if (phaserAmount > 0.0001f)
        {
            const float normalisedModulationDepth = std::sqrt(juce::jlimit(
                0.0f, 1.0f, modulationDepth
                    / juce::jmax(1.0f, sampleRateFloat
                                * maximumModulationDelaySeconds)));
            const float internalResonance = 0.82f * phaserResonance;
            const float stagePosition = juce::jlimit(
                0.0f, 5.0f, (phaserStages - 2.0f) * 0.5f);
            const int lowerStageChoice = juce::jlimit(
                0, 5, static_cast<int>(std::floor(stagePosition)));
            const int upperStageChoice = juce::jmin(5, lowerStageChoice + 1);
            const float stageBlend = stagePosition
                                   - static_cast<float>(lowerStageChoice);
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float delayMovement = wowSine * wowDepth
                                          + flutterSine[index] * flutterDepth;
                const float delayed = readDelaySample(
                    channel, tapeDelaySamples[index] + delayMovement);
                const float sweepOctaves = 3.25f * normalisedModulationDepth;
                const float phaserFrequency = juce::jlimit(
                    70.0f, juce::jmin(9000.0f, sampleRateFloat * 0.42f),
                    900.0f * std::pow(2.0f,
                        modulationWave[index] * sweepOctaves));
                const float tangent = std::tan(
                    juce::MathConstants<float>::pi * phaserFrequency
                    / sampleRateFloat);
                const float allpassCoefficient = (tangent - 1.0f)
                                               / (tangent + 1.0f);
                float phased = delayed
                             + phaserFeedbackState[index] * internalResonance;
                std::array<float, phaserStageCount / 2> stageOutputs {};
                for (size_t stage = 0; stage < phaserStageCount; ++stage)
                {
                    phased = processAllpass(
                        phased, allpassCoefficient,
                        phaserAllpassState[index][stage]);
                    if ((stage & 1u) != 0u)
                        stageOutputs[stage / 2u] = phased;
                }

                const float selectedPhased = stageOutputs[
                    static_cast<size_t>(lowerStageChoice)]
                    + stageBlend * (stageOutputs[
                        static_cast<size_t>(upperStageChoice)]
                        - stageOutputs[static_cast<size_t>(lowerStageChoice)]);
                phaserFeedbackState[index] = applyFeedbackSaturation(
                    selectedPhased, 1.8f);
                phaserWet[index] = sanitiseSample(
                    0.5f * (delayed + selectedPhased), 16.0f);
            }
        }

        const float tapeLowpassCoefficient = tapeLowpassCoefficientValue.getNextValue();
        const float tapeHighpassCoefficient = tapeHighpassCoefficientValue.getNextValue();
        if (tapeAmount > 0.0001f)
        {
            tapeWet[0] = readDelaySample(0, tapeDelaySamples[0] + tapeModulation[0]);
            tapeWet[1] = readDelaySample(1, tapeDelaySamples[1] + tapeModulation[1]);

            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                tapeLowpassState[index] = (1.0f - tapeLowpassCoefficient) * tapeWet[index]
                                        + tapeLowpassCoefficient * tapeLowpassState[index];
                tapeLowpassState2[index] = (1.0f - tapeLowpassCoefficient)
                                         * tapeLowpassState[index]
                                         + tapeLowpassCoefficient * tapeLowpassState2[index];
                tapeHighpassState[index] = tapeHighpassCoefficient
                                         * (tapeHighpassState[index] + tapeLowpassState2[index]
                                            - tapeHighpassInput[index]);
                tapeHighpassInput[index] = tapeLowpassState2[index];
                const float tapeHeadroom = juce::jmap(ageForSample, 1.35f, 0.75f);
                tapeWet[index] = applyFeedbackSaturation(tapeHighpassState[index],
                                                         tapeHeadroom);
            }
        }

        const float tapeIILowpassCoefficient =
            tapeIILowpassCoefficientValue.getNextValue();
        const float tapeIIHighpassCoefficient =
            tapeIIHighpassCoefficientValue.getNextValue();
        if (tapeIIAmount > 0.0001f)
        {
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float transportDelay = advanceTapeIITransport(
                    tapeIITransport[index], straightTargetDelay[index]);
                const float delayedSample = readDelaySample(
                    channel, transportDelay + tapeIIModulation[index]);

                tapeIILowpassState[index] =
                    (1.0f - tapeIILowpassCoefficient) * delayedSample
                    + tapeIILowpassCoefficient * tapeIILowpassState[index];
                tapeIILowpassState2[index] =
                    (1.0f - tapeIILowpassCoefficient)
                        * tapeIILowpassState[index]
                    + tapeIILowpassCoefficient * tapeIILowpassState2[index];
                tapeIIHighpassState[index] = tapeIIHighpassCoefficient
                    * (tapeIIHighpassState[index]
                        + tapeIILowpassState2[index]
                        - tapeIIHighpassInput[index]);
                tapeIIHighpassInput[index] = tapeIILowpassState2[index];

                const float saturationGain = 1.10f
                                           + ageForSample * 1.40f;
                const float saturationBias = 0.02f
                                           + ageForSample * 0.07f;
                const float zeroOffset = std::tanh(saturationBias);
                const float slope = juce::jmax(
                    0.05f, 1.0f - zeroOffset * zeroOffset);
                const float magnetic = (std::tanh(
                    tapeIIHighpassState[index] * saturationGain
                        + saturationBias) - zeroOffset)
                    / (saturationGain * slope);
                const float headroom = juce::jmap(
                    ageForSample, 1.80f, 0.90f);
                tapeIIWet[index] = applyFeedbackSaturation(
                    magnetic, headroom);
            }
        }

        const float colourLowpassCoefficient =
            colourLowpassCoefficientValue.getNextValue();
        const float colourHighpassCoefficient =
            colourHighpassCoefficientValue.getNextValue();
        if (colourAmount > 0.0001f)
        {
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                // MOD, WOW and FLUTTER move the same bounded virtual-clock
                // target as the Time control.  Keeping all delay movement in
                // one trajectory retains the approved manual-time glide and
                // prevents deep or fast modulation from stalling or reversing
                // the read head before the cubic interpolator.
                const float modulationTarget = straightTargetDelay[index]
                                             + userModulation[index];
                const float transportDelay = advanceColourTransport(
                    colourTransport[index], modulationTarget);
                const float direct = readColourDelaySample(
                    channel, transportDelay);

                // A restrained compander path supplies the smooth, dense
                // bucket-style body without obscuring the approved transport.
                // AGE is the morph depth, so 0% returns the cubic read exactly.
                float compact = std::copysign(
                    std::sqrt(std::abs(direct)), direct);
                const float levels = juce::jmap(
                    ageForSample * ageForSample, 65536.0f, 4096.0f);
                compact = std::round(compact * levels) / levels;
                const float noiseLevel = ageForSample * ageForSample
                                       * 0.00022f;
                compact += nextNoiseSample(colourNoiseState[index])
                         * noiseLevel
                         * noiseExcitationGain(compact, normalFeedback);
                float expanded = std::copysign(
                    compact * compact, compact);

                colourLowpassState[index] =
                    (1.0f - colourLowpassCoefficient) * expanded
                    + colourLowpassCoefficient
                        * colourLowpassState[index];
                colourLowpassState2[index] =
                    (1.0f - colourLowpassCoefficient)
                        * colourLowpassState[index]
                    + colourLowpassCoefficient
                        * colourLowpassState2[index];
                colourHighpassState[index] = colourHighpassCoefficient
                    * (colourHighpassState[index]
                        + colourLowpassState2[index]
                        - colourHighpassInput[index]);
                colourHighpassInput[index] = colourLowpassState2[index];

                const float saturationGain = 1.0f
                                           + ageForSample * 1.30f;
                const float saturationBias = ageForSample * 0.035f;
                const float zeroOffset = std::tanh(saturationBias);
                const float slope = juce::jmax(
                    0.05f, 1.0f - zeroOffset * zeroOffset);
                const float coloured = (std::tanh(
                    colourHighpassState[index] * saturationGain
                        + saturationBias) - zeroOffset)
                    / (saturationGain * slope);
                colourWet[index] = direct + ageForSample
                    * (coloured - direct);
            }
        }

        if (twinTapeAmount > 0.0001f)
        {
            std::array<std::array<float, delayChannelCount>,
                       delayChannelCount> headWet {};
            for (int head = 0; head < delayChannelCount; ++head)
            {
                const auto headIndex = static_cast<size_t>(head);
                const float speedRatio = twinTapeSpeedValue[headIndex]
                    .getNextValue();
                const float reverseBlend = twinTapeReverseValue[headIndex]
                    .getNextValue();
                const float headAge = twinTapeAgeValue[headIndex]
                    .getNextValue();
                const float shineCoefficient =
                    twinTapeShineCoefficientValue[headIndex].getNextValue();
                const float headGain = twinTapeGainValue[headIndex]
                    .getNextValue();
                const float ageWear = headAge * std::sqrt(headAge);
                const float ageSine = static_cast<float>(std::sin(
                    juce::MathConstants<double>::twoPi
                        * twinTapeAgePhase[headIndex]));
                const float ageFlutter = static_cast<float>(std::sin(
                    juce::MathConstants<double>::twoPi
                        * (twinTapeAgePhase[headIndex] * 17.0
                           + static_cast<double>(head) * 0.13)));
                const float headDelay = tapeDelaySamples[headIndex];
                const float reverseTransportDelay = advanceColourTransport(
                    twinTapeReverseTransport[headIndex], headDelay);

                for (int channel = 0; channel < delayChannelCount; ++channel)
                {
                    const auto channelIndex = static_cast<size_t>(channel);
                    const float ageRandom = nextRandomModulation(
                        twinTapeAgeModulation[headIndex][channelIndex],
                        0.70f + 0.31f * static_cast<float>(head)
                            + 0.17f * static_cast<float>(channel));
                    // AGE now has its own clearly audible tape-wear contour:
                    // independent slow warble creates the two-head chorus,
                    // wandering speed error prevents a mechanical LFO sound,
                    // and a shallow faster component supplies worn-capstan
                    // flutter.  The 1.5-power curve leaves the first part of
                    // the control restrained while still making its upper
                    // range useful.
                    const float ageMotion = ageWear
                        * (ageSine * sampleRateFloat * 0.00280f
                           + ageRandom * sampleRateFloat * 0.00105f
                           + ageFlutter * sampleRateFloat * 0.00018f);
                    const float readDelay = juce::jlimit(
                        32.0f, maximumDelaySamples,
                        headDelay + userModulation[channelIndex]
                            + ageMotion);
                    const float forward = readPitchDelayWithPhase(
                        channel, readDelay, speedRatio,
                        twinTapeForwardPhase[headIndex]);
                    const float reverseDelay = juce::jlimit(
                        32.0f, maximumDelaySamples,
                        reverseTransportDelay
                            + userModulation[channelIndex]
                            + ageMotion);
                    // A reverse head moves against the continuously written
                    // delay. Scaling the splice by (1 + speed) / speed makes
                    // the audible reverse loop last Time / speed: one full
                    // Time at Normal, two at Slow and half at Fast. This
                    // lengthens the Hann-overlapped grains without changing
                    // their pitch, while the Colour-style transport gives
                    // Time gestures a fluid glide instead of rigid resizing.
                    const float reverseSplice = reverseDelay
                        * (1.0f + speedRatio)
                        / juce::jmax(0.25f, speedRatio);
                    const float reversed = readReversePitchDelayWithPhase(
                        channel, reverseSplice, speedRatio,
                        twinTapeReversePhase[headIndex]);
                    float liveHead = forward
                                   + reverseBlend * (reversed - forward);

                    auto& lowpass =
                        twinTapeLowpassState[headIndex][channelIndex];
                    const float sharedAgeCoefficient = shineCoefficient
                        + ageForSample * 0.25f
                            * (1.0f - shineCoefficient);
                    lowpass = (1.0f - sharedAgeCoefficient) * liveHead
                            + sharedAgeCoefficient * lowpass;
                    // Dropouts are event-like rather than a permanent level
                    // loss.  They remain absent at 0%, become occasional in
                    // the upper half, and never mute the tape completely.
                    const float dropoutEvent = juce::jlimit(
                        0.0f, 1.0f,
                        (std::abs(ageRandom + ageFlutter * 0.22f) - 0.48f)
                            / 0.52f);
                    const float dropout = 1.0f
                        - ageWear * dropoutEvent * dropoutEvent * 0.48f;
                    float coloured = lowpass * dropout;
                    coloured += nextNoiseSample(
                        twinTapeNoiseState[headIndex][channelIndex])
                        * ageWear * 0.00110f
                        * noiseExcitationGain(
                            coloured, normalFeedback, 10.0f);
                    const float saturationGain = 1.0f + ageWear * 2.10f
                                               + ageForSample * 0.90f;
                    const float saturationBias = ageForSample * 0.025f;
                    const float zeroOffset = std::tanh(saturationBias);
                    const float zeroSlope = juce::jmax(
                        0.05f, 1.0f - zeroOffset * zeroOffset);
                    coloured = (std::tanh(
                        coloured * saturationGain + saturationBias)
                            - zeroOffset)
                        / (saturationGain * zeroSlope);
                    headWet[headIndex][channelIndex] = sanitiseSample(
                        coloured * headGain, 16.0f);
                }

                twinTapeAgePhase[headIndex] +=
                    (head == 0 ? 0.23 : 0.31) / currentSampleRate;
                if (twinTapeAgePhase[headIndex] >= 1.0)
                    twinTapeAgePhase[headIndex] -= 1.0;

            }

            const float separation = std::abs(spread);
            const bool swapHeads = spread < 0.0f;
            const float fullLeft = 0.5f
                * (headWet[0][0] + headWet[1][0]);
            const float fullRight = 0.5f
                * (headWet[0][1] + headWet[1][1]);
            const float separatedLeft = swapHeads
                ? headWet[1][0] : headWet[0][0];
            const float separatedRight = swapHeads
                ? headWet[0][1] : headWet[1][1];
            twinTapeWet[0] = fullLeft
                           + separation * (separatedLeft - fullLeft);
            twinTapeWet[1] = fullRight
                           + separation * (separatedRight - fullRight);

        }

        const float chromeTapeLowpassCoefficient =
            chromeTapeLowpassCoefficientValue.getNextValue();
        const float chromeTapeHighpassCoefficient =
            chromeTapeHighpassCoefficientValue.getNextValue();
        if (chromeTapeAmount > 0.0001f)
        {
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float delayedSample = readDelaySample(
                    channel, tapeDelaySamples[index]
                        + chromeTapeModulation[index]);
                chromeTapeLowpassState[index] =
                    (1.0f - chromeTapeLowpassCoefficient) * delayedSample
                    + chromeTapeLowpassCoefficient
                        * chromeTapeLowpassState[index];
                chromeTapeLowpassState2[index] =
                    (1.0f - chromeTapeLowpassCoefficient)
                        * chromeTapeLowpassState[index]
                    + chromeTapeLowpassCoefficient
                        * chromeTapeLowpassState2[index];
                chromeTapeHighpassState[index] =
                    chromeTapeHighpassCoefficient
                    * (chromeTapeHighpassState[index]
                        + chromeTapeLowpassState2[index]
                        - chromeTapeHighpassInput[index]);
                chromeTapeHighpassInput[index] =
                    chromeTapeLowpassState2[index];

                const float chromeHeadroom = juce::jmap(
                    ageForSample, 2.40f, 0.90f);
                chromeTapeWet[index] = applyFeedbackSaturation(
                    chromeTapeHighpassState[index], chromeHeadroom);
            }
        }

        if (bbdAmount > 0.0001f)
        {
            const float quantisationLevels = juce::jmap(ageForSample, 8192.0f, 768.0f);
            const float noiseLevel = 0.00020f + ageForSample * ageForSample * 0.0035f;

            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float delayedSample = readDelaySample(
                    channel, tapeDelaySamples[index] + bbdModulation[index]);
                const float compressed = std::copysign(std::sqrt(std::abs(delayedSample)),
                                                       delayedSample);
                const float quantised = std::round(compressed * quantisationLevels)
                                      / quantisationLevels;
                // Keep the compander itself memoryless. Filtering between
                // square-root compression and square expansion is not
                // energy-neutral and can manufacture loop gain from certain
                // waveforms. Expand the coloured/quantised signal first, then
                // let the physical BBD filters provide predictable loss.
                const float signalTrackedNoise = noiseLevel
                    * noiseExcitationGain(quantised, normalFeedback);
                const float noisy = quantised
                                  + nextNoiseSample(bbdNoiseState[index])
                                        * signalTrackedNoise;
                const float expanded = std::copysign(noisy * noisy, noisy);
                const float lowpassCoefficient = bbdLowpassCoefficientValue[index].getNextValue();
                const float highpassCoefficient = bbdHighpassCoefficientValue[index].getNextValue();
                bbdLowpassState[index] = (1.0f - lowpassCoefficient) * expanded
                                       + lowpassCoefficient * bbdLowpassState[index];
                bbdLowpassState2[index] = (1.0f - lowpassCoefficient)
                                        * bbdLowpassState[index]
                                        + lowpassCoefficient * bbdLowpassState2[index];
                bbdHighpassState[index] = highpassCoefficient
                                        * (bbdHighpassState[index] + bbdLowpassState2[index]
                                           - bbdHighpassInput[index]);
                bbdHighpassInput[index] = bbdLowpassState2[index];
                bbdWet[index] = applyFeedbackSaturation(
                    bbdHighpassState[index], 1.40f);
            }
        }

        if (analogAmount > 0.0001f)
        {
            const float quantisationLevels = juce::jmap(
                ageForSample, 16384.0f, 1536.0f);
            const float noiseLevel = 0.00010f
                                   + ageForSample * ageForSample * 0.00175f;

            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float delayedSample = readDelaySample(
                    channel, tapeDelaySamples[index] + analogModulation[index]);
                const float compressed = std::copysign(
                    std::sqrt(std::abs(delayedSample)), delayedSample);
                const float quantised = std::round(compressed * quantisationLevels)
                                      / quantisationLevels;
                const float signalTrackedNoise = noiseLevel
                    * noiseExcitationGain(quantised, normalFeedback);
                const float noisy = quantised
                    + nextNoiseSample(analogNoiseState[index])
                        * signalTrackedNoise;
                const float expanded = std::copysign(noisy * noisy, noisy);
                const float lowpassCoefficient =
                    analogLowpassCoefficientValue[index].getNextValue();
                const float highpassCoefficient =
                    analogHighpassCoefficientValue[index].getNextValue();
                analogLowpassState[index] =
                    (1.0f - lowpassCoefficient) * expanded
                    + lowpassCoefficient * analogLowpassState[index];
                analogLowpassState2[index] =
                    (1.0f - lowpassCoefficient) * analogLowpassState[index]
                    + lowpassCoefficient * analogLowpassState2[index];
                analogHighpassState[index] = highpassCoefficient
                    * (analogHighpassState[index]
                        + analogLowpassState2[index]
                        - analogHighpassInput[index]);
                analogHighpassInput[index] = analogLowpassState2[index];
                const float saturationGain = 1.35f + ageForSample * 2.40f;
                const float saturationBias = 0.035f + ageForSample * 0.10f;
                const float zeroOffset = std::tanh(saturationBias);
                const float slope = juce::jmax(
                    0.05f, 1.0f - zeroOffset * zeroOffset);
                const float coloured =
                    (std::tanh(analogHighpassState[index] * saturationGain
                               + saturationBias)
                        - zeroOffset)
                    / (saturationGain * slope);
                analogWet[index] = applyFeedbackSaturation(
                    coloured, juce::jmap(ageForSample, 1.90f, 1.15f));
            }
        }

        const float hifiLowpassCoefficient = hifiLowpassCoefficientValue.getNextValue();
        const float hifiHighpassCoefficient = hifiHighpassCoefficientValue.getNextValue();
        if (hifiAmount > 0.0001f)
        {
            const float asperityLevel = 0.000015f
                                      + ageForSample * ageForSample * 0.00055f;
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float delayedSample = readDelaySample(
                    channel, tapeDelaySamples[index] + hifiModulation[index]);
                hifiLowpassState[index] = (1.0f - hifiLowpassCoefficient) * delayedSample
                                        + hifiLowpassCoefficient * hifiLowpassState[index];
                hifiHighpassState[index] = hifiHighpassCoefficient
                                         * (hifiHighpassState[index] + hifiLowpassState[index]
                                            - hifiHighpassInput[index]);
                hifiHighpassInput[index] = hifiLowpassState[index];
                const float asperity = nextNoiseSample(hifiNoiseState[index])
                                      * asperityLevel
                                      * noiseExcitationGain(
                                          hifiHighpassState[index],
                                          normalFeedback);
                const float hifiHeadroom = juce::jmap(ageForSample, 1.80f, 1.15f);
                hifiWet[index] = applyFeedbackSaturation(hifiHighpassState[index] + asperity,
                                                         hifiHeadroom);
            }
        }

        const float lofiLowpassCoefficient = lofiLowpassCoefficientValue.getNextValue();
        const float lofiHighpassCoefficient = lofiHighpassCoefficientValue.getNextValue();
        if (lofiAmount > 0.0001f)
        {
            const float quantisationLevels = juce::jmap(
                lofiWearForSample * lofiWearForSample, 1536.0f, 128.0f);
            const float noiseLevel = 0.0008f
                                   + lofiWearForSample * lofiWearForSample * 0.0060f;
            const float saturationGain = 1.75f + lofiWearForSample * 4.0f;
            const float saturationBias = 0.08f + lofiWearForSample * 0.28f;
            const float zeroOffset = std::tanh(saturationBias);
            const float biasSlope = juce::jmax(0.05f,
                1.0f - zeroOffset * zeroOffset);
            const float outputCompensation = 0.95f
                                           / (saturationGain * biasSlope);

            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float delayedSample = readDelaySample(
                    channel, tapeDelaySamples[index] + lofiModulation[index]);
                lofiLowpassState[index] = (1.0f - lofiLowpassCoefficient)
                                        * delayedSample
                                        + lofiLowpassCoefficient
                                        * lofiLowpassState[index];
                lofiLowpassState2[index] = (1.0f - lofiLowpassCoefficient)
                                         * lofiLowpassState[index]
                                         + lofiLowpassCoefficient
                                         * lofiLowpassState2[index];
                lofiHighpassState[index] = lofiHighpassCoefficient
                                         * (lofiHighpassState[index]
                                            + lofiLowpassState2[index]
                                            - lofiHighpassInput[index]);
                lofiHighpassInput[index] = lofiLowpassState2[index];

                const float motionGain = juce::jlimit(
                    0.72f, 1.28f,
                    1.0f
                        + lofiSlowMotion[index]
                            * (0.035f + lofiWearForSample * 0.080f)
                        + lofiScrapeMotion[index]
                            * (0.010f + lofiWearForSample * 0.025f));
                const float worn = lofiHighpassState[index] * motionGain;
                const float noisy = worn
                                  + nextNoiseSample(lofiNoiseState[index])
                                    * noiseLevel
                                    * noiseExcitationGain(
                                        worn, normalFeedback, 12.0f);
                const float quantised = std::round(noisy * quantisationLevels)
                                      / quantisationLevels;
                const float asymmetric = (std::tanh(
                    quantised * saturationGain + saturationBias) - zeroOffset)
                    * outputCompensation;
                lofiWet[index] = applyFeedbackSaturation(asymmetric, 1.15f);
            }
        }

        const float ghostLowpassCoefficient = ghostLowpassCoefficientValue.getNextValue();
        const float ghostHighpassCoefficient = ghostHighpassCoefficientValue.getNextValue();
        if (ghostAmount > 0.0001f)
        {
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float delayedSample = readDelaySample(
                    channel, tapeDelaySamples[index] + ghostModulation[index]);
                const float shifted = processGhostFrequencyShift(delayedSample, channel);
                ghostLowpassState[index] = (1.0f - ghostLowpassCoefficient) * shifted
                                         + ghostLowpassCoefficient * ghostLowpassState[index];
                ghostHighpassState[index] = ghostHighpassCoefficient
                                          * (ghostHighpassState[index]
                                             + ghostLowpassState[index]
                                             - ghostHighpassInput[index]);
                ghostHighpassInput[index] = ghostLowpassState[index];
                const float ghostHeadroom = juce::jmap(ageForSample, 1.60f, 0.95f);
                ghostWet[index] = applyFeedbackSaturation(ghostHighpassState[index],
                                                          ghostHeadroom);
            }

        }

        if (pitchAmount > 0.0001f)
        {
            pitchWet[0] = quantiseFloatingConverter(
                readPitchDelay(0,
                               tapeDelaySamples[0] + userModulation[0],
                               pitchRatioLeft),
                converterLevels);
            pitchWet[1] = quantiseFloatingConverter(
                readPitchDelay(1,
                               tapeDelaySamples[1] + userModulation[1],
                               pitchRatioRight),
                converterLevels);
        }

        if (grainAmount > 0.0001f)
        {
            grainWet[0] = quantiseFloatingConverter(
                readGrainDelayWithPhase(
                    0, tapeDelaySamples[0] + userModulation[0],
                    pitchRatioLeft, grainWindowSamples,
                    grainScatterSamples, grainPhase),
                converterLevels);
            grainWet[1] = quantiseFloatingConverter(
                readGrainDelayWithPhase(
                    1, tapeDelaySamples[1] + userModulation[1],
                    pitchRatioRight, grainWindowSamples,
                    grainScatterSamples, grainPhase),
                converterLevels);
        }

        if (reversePitchAmount > 0.0001f)
        {
            reversePitchWet[0] = quantiseFloatingConverter(
                readReversePitchDelay(
                    0, tapeDelaySamples[0] + userModulation[0],
                    pitchRatioLeft),
                converterLevels);
            reversePitchWet[1] = quantiseFloatingConverter(
                readReversePitchDelay(
                    1, tapeDelaySamples[1] + userModulation[1],
                    pitchRatioRight),
                converterLevels);
        }

        if (pureReverseAmount > 0.0001f)
        {
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float offsetDelay = juce::jlimit(
                    1.0f, maximumDelaySamples,
                    (tapeDelaySamples[index] + userModulation[index])
                        * echoOffsetScale);
                pureReverseWet[index] = readReversePitchDelayWithPhase(
                    channel, offsetDelay, 1.0f, pureReversePhase);
            }
        }

        if (reverseForwardAmount > 0.0001f)
        {
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float delaySamples = tapeDelaySamples[index]
                                         + userModulation[index];
                const float offsetDelay = juce::jlimit(
                    1.0f, maximumDelaySamples,
                    delaySamples * echoOffsetScale);
                reverseForwardWet[index] = readDelaySample(
                    channel, delaySamples);
                reverseForwardLoopWet[index] = readReversePitchDelayWithPhase(
                    channel, offsetDelay, 1.0f, reverseForwardPhase);
            }
        }

        if (chaosAmount > 0.0001f || reverseChaosAmount > 0.0001f)
        {
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float chaoticDelay = juce::jlimit(
                    1.0f, maximumDelaySamples,
                    tapeDelaySamples[index] * chaosDelayScale[index]
                        * echoOffsetScale + userModulation[index]);
                if (chaosAmount > 0.0001f)
                    chaosWet[index] = readPitchDelayWithPhase(
                        channel, chaoticDelay, chaosPitchRatio[index],
                        chaosPhase);
                if (reverseChaosAmount > 0.0001f)
                    reverseChaosWet[index] = readReversePitchDelayWithPhase(
                        channel, chaoticDelay, chaosPitchRatio[index],
                        reverseChaosPhase);
            }
        }

        if (lushPitchAmount > 0.0001f)
        {
            const std::array<float, delayChannelCount> shifted
            {
                readPitchDelayWithPhase(
                    0, tapeDelaySamples[0] + userModulation[0],
                    pitchRatioLeft, lushPitchShiftPhase),
                readPitchDelayWithPhase(
                    1, tapeDelaySamples[1] + userModulation[1],
                    pitchRatioRight, lushPitchShiftPhase)
            };
            const std::array<float, delayChannelCount> detuned
            {
                readPitchDelayWithPhase(
                    0, tapeDelaySamples[0] + userModulation[0],
                    detuneRatioLeft, lushPitchDetunePhase),
                readPitchDelayWithPhase(
                    1, tapeDelaySamples[1] + userModulation[1],
                    detuneRatioRight, lushPitchDetunePhase)
            };
            for (int channel = 0; channel < delayChannelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const float base = detuned[index] + pitchMix
                    * (shifted[index] - detuned[index]);
                const float mainRatio = channel == 0
                    ? pitchRatioLeft : pitchRatioRight;
                const float upperHeadroom = juce::jlimit(
                    0.0f, 1.0f, (4.0f - mainRatio) * 0.5f);
                const float shimmerAmount = 0.22f * pitchMix
                    * juce::jlimit(0.0f, 1.0f,
                                   pitchShiftSemitones / 12.0f)
                    * upperHeadroom;
                const float upper = shimmerAmount > 0.0001f
                    ? readPitchDelayWithPhase(
                        channel,
                        tapeDelaySamples[index] + userModulation[index],
                        juce::jmin(4.0f, mainRatio * 2.0f),
                        lushPitchShimmerPhase)
                    : 0.0f;
                const float normaliser = std::sqrt(
                    1.0f + shimmerAmount * shimmerAmount);
                lushPitchWet[index] = sanitiseSample(
                    (base + upper * shimmerAmount) / normaliser,
                    16.0f);
            }
        }

        const float multiTapLowpassCoefficient =
            multiTapLowpassCoefficientValue.getNextValue();
        const float multiTapHighpassCoefficient =
            multiTapHighpassCoefficientValue.getNextValue();
        const float multiTapHeadroomForSample =
            multiTapHeadroomValue.getNextValue();
        std::array<float, multiTapCount> tapDelaySamples {};
        std::array<float, multiTapCount> tapPan {};
        std::array<float, multiTapCount> tapGain {};
        float tapGainSquareSum = 0.0f;
        size_t repeatTapIndex = 0;
        float repeatTapDelay = -1.0f;
        for (size_t tap = 0; tap < multiTapCount; ++tap)
        {
            tapDelaySamples[tap] = multiTapDelayValue[tap].getNextValue();
            tapPan[tap] = multiTapPanValue[tap].getNextValue();
            tapGain[tap] = multiTapLevelValue[tap].getNextValue()
                         * multiTapEnabledValue[tap].getNextValue();
            tapGainSquareSum += tapGain[tap] * tapGain[tap];
            if (tapGain[tap] > 0.0001f
                && tapDelaySamples[tap] >= repeatTapDelay)
            {
                repeatTapDelay = tapDelaySamples[tap];
                repeatTapIndex = tap;
            }
        }

        std::array<float, delayChannelCount> multiTapWet {};
        std::array<float, delayChannelCount> multiTapRepeatWet {};
        if (multiTapAmount > 0.0001f)
        {
            const float tapNormalisation = 1.0f
                / std::sqrt(juce::jmax(1.0f, tapGainSquareSum));
            const bool doubleStageFilter = selectedMode == 1
                || selectedMode == 2 || selectedMode == 7
                || selectedMode == 11 || selectedMode == 12
                || selectedMode == ModeIndex::tapeII
                || selectedMode == ModeIndex::colour;

            for (size_t tap = 0; tap < multiTapCount; ++tap)
            {
                float tapBaseDelay = tapDelaySamples[tap];
                if (selectedMode == ModeIndex::tapeII)
                    tapBaseDelay = advanceTapeIITransport(
                        multiTapTapeIITransport[tap], tapDelaySamples[tap]);

                std::array<float, delayChannelCount> tapUserModulation {};
                std::array<float, delayChannelCount> tapDigitalModulation {};
                std::array<float, delayChannelCount> tapCrystalModulation {};
                for (int channel = 0; channel < delayChannelCount; ++channel)
                {
                    const auto index = static_cast<size_t>(channel);
                    const float directMotion = wowSine * wowDepth
                        + flutterSine[index] * flutterDepth;
                    tapUserModulation[index] = directMotion;
                    tapDigitalModulation[index] = directMotion;
                    tapCrystalModulation[index] = directMotion;

                    if (modulationDepth > 0.0001f)
                    {
                        const double tapOffset = selectedDelayStyle
                                                       == DelayStyleIndex::quad
                            ? static_cast<double>(tap) * 0.25
                            : 0.0;
                        double phase = modulationPhaseTurns + tapOffset
                            + modulationPhaseOffsetTurns(
                                selectedDelayStyle, channel);
                        phase -= std::floor(phase);

                        const float requestedDepth = modulationDepthForDelay(
                            modulationDepth, tapBaseDelay, sampleRateFloat);
                        const float maximumCentredDepth = juce::jmax(
                            0.0f, tapBaseDelay - digitalModulationFloor);
                        const float centredDepth = juce::jmin(
                            requestedDepth, maximumCentredDepth);
                        const float sine = static_cast<float>(std::sin(
                            juce::MathConstants<double>::twoPi * phase));
                        tapUserModulation[index] += sine * centredDepth;

                        const float triangleTarget = 1.0f - 4.0f
                            * std::abs(static_cast<float>(phase) - 0.5f);
                        auto& digitalTriangle =
                            multiTapDigitalTriangleState[tap][index];
                        digitalTriangle =
                            (1.0f - roundedTriangleSmoothingCoefficient)
                                * triangleTarget
                            + roundedTriangleSmoothingCoefficient
                                * digitalTriangle;
                        const float forwardBias = juce::jmax(
                            0.0f, requestedDepth - maximumCentredDepth);
                        tapDigitalModulation[index] += forwardBias
                            + digitalTriangle * requestedDepth;

                        double crystalTapPhase = crystalPhase + tapOffset
                            + modulationPhaseOffsetTurns(
                                selectedDelayStyle, channel);
                        crystalTapPhase -= std::floor(crystalTapPhase);
                        const float crystalTarget = 1.0f - 4.0f
                            * std::abs(static_cast<float>(crystalTapPhase)
                                       - 0.5f);
                        auto& crystalTriangle =
                            multiTapCrystalTriangleState[tap][index];
                        crystalTriangle =
                            (1.0f - roundedTriangleSmoothingCoefficient)
                                * crystalTarget
                            + roundedTriangleSmoothingCoefficient
                                * crystalTriangle;
                        tapCrystalModulation[index] += forwardBias
                            + crystalTriangle * requestedDepth;
                    }
                }

                std::array<float, delayChannelCount> tapModulation =
                    tapUserModulation;
                if (selectedMode == ModeIndex::digital)
                    tapModulation = tapDigitalModulation;
                else if (selectedMode == 1)
                {
                    for (int channel = 0; channel < delayChannelCount; ++channel)
                    {
                        const auto index = static_cast<size_t>(channel);
                        tapModulation[index] = tapeModulation[index]
                            + tapUserModulation[index] - userModulation[index];
                    }
                }
                else if (selectedMode == ModeIndex::tapeII)
                {
                    for (int channel = 0; channel < delayChannelCount; ++channel)
                    {
                        const auto index = static_cast<size_t>(channel);
                        tapModulation[index] = tapeIIModulation[index]
                            + tapUserModulation[index] - userModulation[index];
                    }
                }
                else if (selectedMode == 2)
                {
                    for (int channel = 0; channel < delayChannelCount; ++channel)
                    {
                        const auto index = static_cast<size_t>(channel);
                        tapModulation[index] = bbdModulation[index]
                            + tapUserModulation[index] - userModulation[index];
                    }
                }
                else if (selectedMode == 3)
                {
                    for (int channel = 0; channel < delayChannelCount; ++channel)
                    {
                        const auto index = static_cast<size_t>(channel);
                        tapModulation[index] = hifiModulation[index]
                            + tapUserModulation[index] - userModulation[index];
                    }
                }
                else if (selectedMode == 4)
                {
                    for (int channel = 0; channel < delayChannelCount; ++channel)
                    {
                        const auto index = static_cast<size_t>(channel);
                        tapModulation[index] = ghostModulation[index]
                            + tapUserModulation[index] - userModulation[index];
                    }
                }
                else if (selectedMode == 7)
                    tapModulation = lofiModulation;
                else if (selectedMode == 8)
                    tapModulation = tapCrystalModulation;
                else if (selectedMode == 11)
                {
                    for (int channel = 0; channel < delayChannelCount; ++channel)
                    {
                        const auto index = static_cast<size_t>(channel);
                        tapModulation[index] = chromeTapeModulation[index]
                            + tapUserModulation[index] - userModulation[index];
                    }
                }
                else if (selectedMode == 12)
                {
                    for (int channel = 0; channel < delayChannelCount; ++channel)
                    {
                        const auto index = static_cast<size_t>(channel);
                        tapModulation[index] = analogModulation[index]
                            + tapUserModulation[index] - userModulation[index];
                    }
                }

                float tapSample = 0.0f;
                if (selectedMode == ModeIndex::ghost)
                {
                    const float left = processGhostFrequencyShift(
                        readDelaySample(
                            0, tapBaseDelay + tapModulation[0]),
                        0, multiTapGhostHilbertA[tap][0],
                        multiTapGhostHilbertB[tap][0]);
                    const float right = processGhostFrequencyShift(
                        readDelaySample(
                            1, tapBaseDelay + tapModulation[1]),
                        1, multiTapGhostHilbertA[tap][1],
                        multiTapGhostHilbertB[tap][1]);
                    tapSample = 0.5f * (left + right);
                }
                else if (selectedMode == 5)
                {
                    const float left = readPitchDelayWithPhase(
                        0, tapDelaySamples[tap] + tapModulation[0],
                        pitchRatioLeft, multiTapPitchPhase[tap]);
                    const float right = readPitchDelayWithPhase(
                        1, tapDelaySamples[tap] + tapModulation[1],
                        pitchRatioRight, multiTapPitchPhase[tap]);
                    tapSample = 0.5f * (left + right);
                }
                else if (selectedMode == 6)
                {
                    const float left = readReversePitchDelayWithPhase(
                        0, tapDelaySamples[tap], pitchRatioLeft,
                        multiTapReversePitchPhase[tap], true);
                    const float right = readReversePitchDelayWithPhase(
                        1, tapDelaySamples[tap], pitchRatioRight,
                        multiTapReversePitchPhase[tap], true);
                    tapSample = 0.5f * (left + right);
                }
                else if (selectedMode == ModeIndex::grain)
                {
                    const float left = readGrainDelayWithPhase(
                        0, tapDelaySamples[tap] + tapModulation[0],
                        pitchRatioLeft, grainWindowSamples,
                        grainScatterSamples, multiTapGrainPhase[tap]);
                    const float right = readGrainDelayWithPhase(
                        1, tapDelaySamples[tap] + tapModulation[1],
                        pitchRatioRight, grainWindowSamples,
                        grainScatterSamples, multiTapGrainPhase[tap]);
                    tapSample = 0.5f * (left + right);
                }
                else if (selectedMode == ModeIndex::chaos)
                {
                    const float left = readPitchDelayWithPhase(
                        0, juce::jlimit(1.0f, maximumDelaySamples,
                            tapDelaySamples[tap] * chaosDelayScale[0]
                                * echoOffsetScale + tapModulation[0]),
                        chaosPitchRatio[0], multiTapChaosPhase[tap]);
                    const float right = readPitchDelayWithPhase(
                        1, juce::jlimit(1.0f, maximumDelaySamples,
                            tapDelaySamples[tap] * chaosDelayScale[1]
                                * echoOffsetScale + tapModulation[1]),
                        chaosPitchRatio[1], multiTapChaosPhase[tap]);
                    tapSample = 0.5f * (left + right);
                }
                else if (selectedMode == ModeIndex::pureReverse)
                {
                    const float left = readReversePitchDelayWithPhase(
                        0, juce::jlimit(1.0f, maximumDelaySamples,
                            tapDelaySamples[tap] * echoOffsetScale), 1.0f,
                        multiTapPureReversePhase[tap]);
                    const float right = readReversePitchDelayWithPhase(
                        1, juce::jlimit(1.0f, maximumDelaySamples,
                            tapDelaySamples[tap] * echoOffsetScale), 1.0f,
                        multiTapPureReversePhase[tap]);
                    tapSample = 0.5f * (left + right);
                }
                else if (selectedMode == ModeIndex::reverseChaos)
                {
                    const float left = readReversePitchDelayWithPhase(
                        0, juce::jlimit(1.0f, maximumDelaySamples,
                            tapDelaySamples[tap] * chaosDelayScale[0]
                                * echoOffsetScale + tapModulation[0]),
                        chaosPitchRatio[0], multiTapReverseChaosPhase[tap]);
                    const float right = readReversePitchDelayWithPhase(
                        1, juce::jlimit(1.0f, maximumDelaySamples,
                            tapDelaySamples[tap] * chaosDelayScale[1]
                                * echoOffsetScale + tapModulation[1]),
                        chaosPitchRatio[1], multiTapReverseChaosPhase[tap]);
                    tapSample = 0.5f * (left + right);
                }
                else if (selectedMode == ModeIndex::reverseForward)
                {
                    const float forwardLeft = readDelaySample(
                        0, tapDelaySamples[tap] + tapModulation[0]);
                    const float forwardRight = readDelaySample(
                        1, tapDelaySamples[tap] + tapModulation[1]);
                    const float reverseLeft = readReversePitchDelayWithPhase(
                        0, juce::jlimit(1.0f, maximumDelaySamples,
                            (tapDelaySamples[tap] + tapModulation[0])
                                * echoOffsetScale), 1.0f,
                        multiTapReverseForwardPhase[tap]);
                    const float reverseRight = readReversePitchDelayWithPhase(
                        1, juce::jlimit(1.0f, maximumDelaySamples,
                            (tapDelaySamples[tap] + tapModulation[1])
                                * echoOffsetScale), 1.0f,
                        multiTapReverseForwardPhase[tap]);
                    tapSample = 0.25f * (forwardLeft + forwardRight
                                       + reverseLeft + reverseRight);
                }
                else if (selectedMode == 10)
                {
                    const float shiftedLeft = readPitchDelayWithPhase(
                        0, tapDelaySamples[tap] + tapModulation[0],
                        pitchRatioLeft, multiTapLushShiftPhase[tap]);
                    const float shiftedRight = readPitchDelayWithPhase(
                        1, tapDelaySamples[tap] + tapModulation[1],
                        pitchRatioRight, multiTapLushShiftPhase[tap]);
                    const float detunedLeft = readPitchDelayWithPhase(
                        0, tapDelaySamples[tap] + tapModulation[0],
                        detuneRatioLeft, multiTapLushDetunePhase[tap]);
                    const float detunedRight = readPitchDelayWithPhase(
                        1, tapDelaySamples[tap] + tapModulation[1],
                        detuneRatioRight, multiTapLushDetunePhase[tap]);
                    const float shifted = 0.5f
                        * (shiftedLeft + shiftedRight);
                    const float detuned = 0.5f
                        * (detunedLeft + detunedRight);
                    const float averageRatio = 0.5f
                        * (pitchRatioLeft + pitchRatioRight);
                    const float upperHeadroom = juce::jlimit(
                        0.0f, 1.0f, (4.0f - averageRatio) * 0.5f);
                    const float shimmerAmount = 0.22f * pitchMix
                        * juce::jlimit(0.0f, 1.0f,
                                       pitchShiftSemitones / 12.0f)
                        * upperHeadroom;
                    float upper = 0.0f;
                    if (shimmerAmount > 0.0001f)
                    {
                        const float upperLeft = readPitchDelayWithPhase(
                            0, tapDelaySamples[tap] + tapModulation[0],
                            juce::jmin(4.0f, pitchRatioLeft * 2.0f),
                            multiTapLushShimmerPhase[tap]);
                        const float upperRight = readPitchDelayWithPhase(
                            1, tapDelaySamples[tap] + tapModulation[1],
                            juce::jmin(4.0f, pitchRatioRight * 2.0f),
                            multiTapLushShimmerPhase[tap]);
                        upper = 0.5f * (upperLeft + upperRight);
                    }
                    const float base = detuned
                        + pitchMix * (shifted - detuned);
                    tapSample = (base + upper * shimmerAmount)
                        / std::sqrt(1.0f
                            + shimmerAmount * shimmerAmount);
                }
                else if (selectedMode == ModeIndex::colour)
                {
                    const float leftDelay = advanceColourTransport(
                        multiTapColourTransport[tap][0],
                        tapBaseDelay + tapModulation[0]);
                    const float rightDelay = advanceColourTransport(
                        multiTapColourTransport[tap][1],
                        tapBaseDelay + tapModulation[1]);
                    const float left = readColourDelaySample(
                        0, leftDelay);
                    const float right = readColourDelaySample(
                        1, rightDelay);
                    tapSample = 0.5f * (left + right);
                }
                else
                {
                    const float left = readDelaySample(
                        0, tapBaseDelay + tapModulation[0]);
                    const float right = readDelaySample(
                        1, tapBaseDelay + tapModulation[1]);
                    tapSample = 0.5f * (left + right);
                }

                const float colourTapDirect = tapSample;

                if (selectedMode == ModeIndex::digital
                    || selectedMode == ModeIndex::pitch
                    || selectedMode == ModeIndex::reversePitch)
                    tapSample = quantiseFloatingConverter(
                        tapSample, converterLevels);

                const bool companderMode = selectedMode == 2
                                        || selectedMode == 12;
                if (companderMode)
                {
                    // Match the stable stereo BBD/Analogue topology: colour
                    // and expand first, then enter the stateful filters.
                    tapSample = std::copysign(
                        std::sqrt(std::abs(tapSample)), tapSample);
                    const float levels = selectedMode == 2
                        ? juce::jmap(ageForSample, 8192.0f, 768.0f)
                        : juce::jmap(ageForSample, 16384.0f, 1536.0f);
                    tapSample = std::round(tapSample * levels) / levels;
                    const float companderNoiseLevel = selectedMode == 2
                        ? 0.00020f
                            + ageForSample * ageForSample * 0.0035f
                        : 0.00010f
                            + ageForSample * ageForSample * 0.00175f;
                    const float trackedNoise = companderNoiseLevel
                        * noiseExcitationGain(tapSample, normalFeedback);
                    tapSample += nextNoiseSample(multiTapNoiseState[tap])
                               * trackedNoise;
                    tapSample = std::copysign(
                        tapSample * tapSample, tapSample);
                }
                else if (selectedMode == ModeIndex::colour)
                {
                    tapSample = std::copysign(
                        std::sqrt(std::abs(tapSample)), tapSample);
                    const float levels = juce::jmap(
                        ageForSample * ageForSample,
                        65536.0f, 4096.0f);
                    tapSample = std::round(tapSample * levels) / levels;
                    tapSample += nextNoiseSample(multiTapNoiseState[tap])
                        * ageForSample * ageForSample * 0.00022f
                        * noiseExcitationGain(tapSample, normalFeedback);
                    tapSample = std::copysign(
                        tapSample * tapSample, tapSample);
                }
                else if (selectedMode == 7)
                {
                    const float levels = juce::jmap(
                        lofiWearForSample * lofiWearForSample,
                        1536.0f, 128.0f);
                    tapSample = std::round(tapSample * levels) / levels;
                }

                multiTapLowpassState[tap] =
                    (1.0f - multiTapLowpassCoefficient) * tapSample
                    + multiTapLowpassCoefficient
                        * multiTapLowpassState[tap];
                float filteredTap = multiTapLowpassState[tap];
                if (doubleStageFilter)
                {
                    multiTapLowpassState2[tap] =
                        (1.0f - multiTapLowpassCoefficient) * filteredTap
                        + multiTapLowpassCoefficient
                            * multiTapLowpassState2[tap];
                    filteredTap = multiTapLowpassState2[tap];
                }
                else
                {
                    multiTapLowpassState2[tap] = filteredTap;
                }
                multiTapHighpassState[tap] = multiTapHighpassCoefficient
                    * (multiTapHighpassState[tap] + filteredTap
                        - multiTapHighpassInput[tap]);
                multiTapHighpassInput[tap] = filteredTap;
                filteredTap = multiTapHighpassState[tap];

                float noiseLevel = 0.0f;
                if (selectedMode == 3)
                    noiseLevel = 0.000015f
                        + ageForSample * ageForSample * 0.00055f;
                else if (selectedMode == 7)
                    noiseLevel = 0.00050f
                        + lofiWearForSample * lofiWearForSample * 0.0060f;
                if (noiseLevel > 0.0f)
                {
                    const float trackedNoise = noiseLevel
                        * noiseExcitationGain(filteredTap, normalFeedback);
                    filteredTap += nextNoiseSample(multiTapNoiseState[tap])
                                 * trackedNoise;
                }
                if (selectedMode == 7 || selectedMode == 12)
                {
                    const float gain = selectedMode == 7
                        ? 1.75f + lofiWearForSample * 4.0f
                        : 1.35f + ageForSample * 2.40f;
                    const float bias = selectedMode == 7
                        ? 0.08f + lofiWearForSample * 0.28f
                        : 0.035f + ageForSample * 0.10f;
                    const float zeroOffset = std::tanh(bias);
                    const float slope = juce::jmax(
                        0.05f, 1.0f - zeroOffset * zeroOffset);
                    filteredTap = (std::tanh(filteredTap * gain + bias)
                                   - zeroOffset) / (gain * slope);
                }
                else if (selectedMode == ModeIndex::tapeII)
                {
                    const float gain = 1.10f + ageForSample * 1.40f;
                    const float bias = 0.02f + ageForSample * 0.07f;
                    const float zeroOffset = std::tanh(bias);
                    const float slope = juce::jmax(
                        0.05f, 1.0f - zeroOffset * zeroOffset);
                    filteredTap = (std::tanh(filteredTap * gain + bias)
                                   - zeroOffset) / (gain * slope);
                }
                else if (selectedMode == ModeIndex::colour)
                {
                    const float gain = 1.0f
                                     + ageForSample * 1.30f;
                    const float bias = ageForSample * 0.035f;
                    const float zeroOffset = std::tanh(bias);
                    const float slope = juce::jmax(
                        0.05f, 1.0f - zeroOffset * zeroOffset);
                    filteredTap = (std::tanh(filteredTap * gain + bias)
                                   - zeroOffset) / (gain * slope);
                }

                const float boundedTap = applyFeedbackSaturation(
                    filteredTap, multiTapHeadroomForSample);
                filteredTap = selectedMode == ModeIndex::colour
                    ? colourTapDirect + ageForSample
                        * (boundedTap - colourTapDirect)
                    : boundedTap;

                const float gain = tapGain[tap] * tapNormalisation;
                const float pan = juce::jlimit(-1.0f, 1.0f, tapPan[tap]);
                const float leftGain = std::sqrt(0.5f * (1.0f - pan));
                const float rightGain = std::sqrt(0.5f * (1.0f + pan));
                multiTapWet[0] += filteredTap * gain * leftGain;
                multiTapWet[1] += filteredTap * gain * rightGain;
                if (tap == repeatTapIndex)
                {
                    // REPEAT feedback comes from one complete head rather
                    // than the audible sum.  This preserves full-strength
                    // modulation and metallic feedback colour while several
                    // coincident heads cannot multiply the loop gain.  Tap
                    // pan belongs only to the audible output: applying it to
                    // the recirculating signal silently weakens Feedback.
                    const float repeatSignal = filteredTap * tapGain[tap];
                    multiTapRepeatWet[0] = repeatSignal;
                    multiTapRepeatWet[1] = repeatSignal;
                }
            }
        }

        if (ghostAmount > 0.0001f)
            advanceGhostOscillators();

        if (grainAmount > 0.0001f)
        {
            grainMotionPhase += static_cast<double>(
                0.08f + modulationRate * (0.12f + grainModulation * 0.88f))
                / currentSampleRate;
            if (grainMotionPhase >= 1.0)
                grainMotionPhase -= 1.0;
        }

        const float lowpassCoefficient = lowpassCoefficientValue.getNextValue();
        const float highpassCoefficient = highpassCoefficientValue.getNextValue();
        std::array<float, delayChannelCount> wet {};

        for (int channel = 0; channel < delayChannelCount; ++channel)
        {
            const auto index = static_cast<size_t>(channel);
            const float stereoWet = digitalWet[index] * digitalAmount
                           + tapeWet[index] * tapeAmount
                           + tapeIIWet[index] * tapeIIAmount
                           + colourWet[index] * colourAmount
                           + twinTapeWet[index] * twinTapeAmount
                           + bbdWet[index] * bbdAmount
                           + hifiWet[index] * hifiAmount
                           + ghostWet[index] * ghostAmount
                           + pitchWet[index] * pitchAmount
                           + grainWet[index] * grainAmount
                           + reversePitchWet[index] * reversePitchAmount
                           + lofiWet[index] * lofiAmount
                           + phaserWet[index] * phaserAmount
                           + lushPitchWet[index] * lushPitchAmount
                           + chromeTapeWet[index] * chromeTapeAmount
                           + analogWet[index] * analogAmount
                           + chaosWet[index] * chaosAmount
                           + pureReverseWet[index] * pureReverseAmount
                           + reverseChaosWet[index] * reverseChaosAmount;
            float filtered = stereoWet * stereoTimingAmount
                           + multiTapWet[index] * multiTapAmount;

            if (lowpassEnabled)
            {
                lowpassState[index] = (1.0f - lowpassCoefficient) * filtered
                                    + lowpassCoefficient * lowpassState[index];
                filtered = lowpassState[index];
            }
            else
            {
                lowpassState[index] = filtered;
            }

            if (highpassEnabled)
            {
                highpassState[index] = highpassCoefficient
                                     * (highpassState[index] + filtered - highpassInput[index]);
                highpassInput[index] = filtered;
                filtered = highpassState[index];
            }
            else
            {
                highpassState[index] = 0.0f;
                highpassInput[index] = filtered;
            }

            wet[index] = sanitiseSample(filtered, 16.0f);
        }

        const float diffusionAmount = diffusionAmountValue.getNextValue();
        const float diffusionSize = diffusionSizeValue.getNextValue();
        const float diffusionSizeFraction = minimumDiffusionSizeFraction
            + (1.0f - minimumDiffusionSizeFraction) * diffusionSize;
        float currentMultiTapReferenceDelay = maximumDelaySamples;
        bool hasCurrentTap = false;
        for (size_t tap = 0; tap < multiTapCount; ++tap)
        {
            if (tapGain[tap] > 0.0001f)
            {
                currentMultiTapReferenceDelay = juce::jmin(
                    currentMultiTapReferenceDelay, tapDelaySamples[tap]);
                hasCurrentTap = true;
            }
        }
        if (! hasCurrentTap)
            currentMultiTapReferenceDelay = 1.0f;
        const std::array<float, delayChannelCount> diffusionReferenceDelay
        {
            tapeDelaySamples[0]
                + multiTapAmount
                    * (currentMultiTapReferenceDelay - tapeDelaySamples[0]),
            tapeDelaySamples[1]
                + multiTapAmount
                    * (currentMultiTapReferenceDelay - tapeDelaySamples[1])
        };
        const std::array<float, delayChannelCount> diffusionSpan
        {
            (diffusionReferenceDelay[0] - 1.0f) * diffusionSizeFraction,
            (diffusionReferenceDelay[1] - 1.0f) * diffusionSizeFraction
        };
        const std::array<float, delayChannelCount> diffused
        {
            processDiffusion(wet[0], 0, diffusionAmount,
                             diffusionSpan[0], 0),
            processDiffusion(wet[1], 1, diffusionAmount,
                             diffusionSpan[1], 0)
        };
        for (int channel = 0; channel < delayChannelCount; ++channel)
        {
            const auto index = static_cast<size_t>(channel);
            wet[index] = sanitiseSample(diffused[index], 16.0f);
        }

        std::array<float, delayChannelCount> reverseForwardAudible {};
        std::array<float, delayChannelCount> reverseForwardLoop {};
        if (reverseForwardAmount > 0.0001f)
        {
            for (int path = 0; path < 2; ++path)
            {
                const auto pathIndex = static_cast<size_t>(path);
                for (int channel = 0; channel < delayChannelCount; ++channel)
                {
                    const auto index = static_cast<size_t>(channel);
                    const float source = path == 0
                        ? reverseForwardWet[index]
                        : reverseForwardLoopWet[index];
                    float filtered = source;
                    if (lowpassEnabled)
                    {
                        reverseForwardLowpassState[pathIndex][index] =
                            (1.0f - lowpassCoefficient) * filtered
                            + lowpassCoefficient
                                * reverseForwardLowpassState[pathIndex][index];
                        filtered = reverseForwardLowpassState[pathIndex][index];
                    }
                    else
                    {
                        reverseForwardLowpassState[pathIndex][index] = filtered;
                    }

                    if (highpassEnabled)
                    {
                        reverseForwardHighpassState[pathIndex][index] =
                            highpassCoefficient
                            * (reverseForwardHighpassState[pathIndex][index]
                                + filtered
                                - reverseForwardHighpassInput[pathIndex][index]);
                        reverseForwardHighpassInput[pathIndex][index] = filtered;
                        filtered = reverseForwardHighpassState[pathIndex][index];
                    }
                    else
                    {
                        reverseForwardHighpassState[pathIndex][index] = 0.0f;
                        reverseForwardHighpassInput[pathIndex][index] = filtered;
                    }

                    const float diffusedPath = processDiffusion(
                        filtered, channel, diffusionAmount,
                        diffusionSpan[index], 2 + path);
                    const float processed = applyFeedbackSaturation(
                        diffusedPath, 3.0f);
                    if (path == 0)
                        reverseForwardAudible[index] = processed;
                    else
                        reverseForwardLoop[index] = processed;
                }
            }
        }

        const std::array<float, delayChannelCount> crystalDiffused
        {
            processDiffusion(crystalWet[0], 0, diffusionAmount,
                             diffusionSpan[0], 1),
            processDiffusion(crystalWet[1], 1, diffusionAmount,
                             diffusionSpan[1], 1)
        };
        std::array<float, delayChannelCount> crystalLoopWet {};
        std::array<float, delayChannelCount> feedbackWet {};
        const float crystalAgeLowpassCoefficient =
            crystalAgeLowpassCoefficientValue.getNextValue();
        for (int channel = 0; channel < delayChannelCount; ++channel)
        {
            const auto index = static_cast<size_t>(channel);
            crystalLoopWet[index] = sanitiseSample(
                crystalDiffused[index], 16.0f);

            float crystalAudible = crystalLoopWet[index];
            if (lowpassEnabled)
            {
                crystalLowpassState[index] = (1.0f - lowpassCoefficient)
                                           * crystalAudible
                                           + lowpassCoefficient
                                           * crystalLowpassState[index];
                crystalAudible = crystalLowpassState[index];
            }
            else
            {
                crystalLowpassState[index] = crystalAudible;
            }

            if (highpassEnabled)
            {
                crystalHighpassState[index] = highpassCoefficient
                    * (crystalHighpassState[index] + crystalAudible
                        - crystalHighpassInput[index]);
                crystalHighpassInput[index] = crystalAudible;
                crystalAudible = crystalHighpassState[index];
            }
            else
            {
                crystalHighpassState[index] = 0.0f;
                crystalHighpassInput[index] = crystalAudible;
            }

            float crystalAged = crystalAudible;
            for (auto& stage : crystalAgeLowpassState[index])
            {
                stage = (1.0f - crystalAgeLowpassCoefficient) * crystalAged
                      + crystalAgeLowpassCoefficient * stage;
                crystalAged = stage;
            }
            crystalAudible += ageForSample * (crystalAged - crystalAudible);

            feedbackWet[index] = sanitiseSample(
                wet[index] + crystalLoopWet[index] * crystalAmount
                    * stereoTimingAmount
                    + reverseForwardLoop[index] * reverseForwardAmount
                    * stereoTimingAmount,
                16.0f);
            wet[index] = sanitiseSample(
                wet[index] + crystalAudible * crystalAmount
                    * stereoTimingAmount
                    + reverseForwardAudible[index] * reverseForwardAmount
                    * stereoTimingAmount,
                16.0f);
        }

        for (int stage = 0; stage < diffusionStageCount; ++stage)
        {
            const auto stageIndex = static_cast<size_t>(stage);
            if (++diffusionWritePosition[stageIndex]
                >= diffusionStageBuffer[stageIndex].getNumSamples())
                diffusionWritePosition[stageIndex] = 0;
        }
        diffusionPhaseA += 0.113 / currentSampleRate;
        diffusionPhaseB += 0.137 / currentSampleRate;
        if (diffusionPhaseA >= 1.0)
            diffusionPhaseA -= 1.0;
        if (diffusionPhaseB >= 1.0)
            diffusionPhaseB -= 1.0;

        const float cross = crossValue.getNextValue();
        const std::array<float, delayChannelCount> loopFeedbackWet
        {
            feedbackWet[0] + multiTapAmount
                * (multiTapRepeatWet[0] - feedbackWet[0]),
            feedbackWet[1] + multiTapAmount
                * (multiTapRepeatWet[1] - feedbackWet[1])
        };
        const std::array<float, delayChannelCount> stereoFeedbackSource
        {
            (1.0f - cross) * loopFeedbackWet[0]
                + cross * loopFeedbackWet[1],
            (1.0f - cross) * loopFeedbackWet[1]
                + cross * loopFeedbackWet[0]
        };
        const std::array<float, delayChannelCount> pingPongLoopInput
        {
            feedback * loopFeedbackWet[1],
            loopFeedbackWet[0]
        };
        constexpr float inverseSqrtTwo = 0.7071067811865475f;
        const std::array<float, delayChannelCount> ratioLoopInput
        {
            feedback * (loopFeedbackWet[0] + loopFeedbackWet[1])
                * inverseSqrtTwo,
            feedback * (loopFeedbackWet[0] - loopFeedbackWet[1])
                * inverseSqrtTwo
        };
        const float phaserLoopNormalisation =
            phaserFeedbackLoopNormalisation(phaserResonance);
        std::array<float, delayChannelCount> feedbackReturn {};
        for (int channel = 0; channel < delayChannelCount; ++channel)
        {
            const auto index = static_cast<size_t>(channel);
            const float stereoLoopInput = feedback
                                        * stereoFeedbackSource[index];
            // In Ping-Pong the first Left-to-Right transfer is direct; FDBK
            // is applied only when Right returns to Left.  The previous
            // cross-feedback approximation multiplied both legs, producing
            // feedback^2 loss on every complete stereo circuit.  Interpolate
            // the two complete topologies so toggling remains click-free.
            const float ratioLoop = stereoLoopInput
                                  + ratioStyle
                                    * (ratioLoopInput[index]
                                       - stereoLoopInput);
            const float loopInput = ratioLoop
                                  + pingPong
                                    * (pingPongLoopInput[index] - ratioLoop);

            // Large downward transposition naturally moves energy out of the
            // audible band. The generic unity-slope tanh below was cancelling
            // that loss above 100%, allowing both Pitch and Pitch Rev to lock
            // very short delays into a permanent sub-bass/DC limit cycle.
            // Restore a small amount of transposition-dependent loop loss only
            // in the regenerative range. At still-higher settings the loop
            // remains capable of intentional self-oscillation.
            const float pitchOctaves = juce::jlimit(
                0.0f, 2.0f,
                std::abs(std::log2(index == 0u
                    ? pitchRatioLeft : pitchRatioRight)));
            const float pitchTrimPosition = juce::jlimit(
                0.0f, 1.0f, (normalFeedback - 1.0f) / 0.067f);
            const float pitchTrimBlend = pitchTrimPosition
                * pitchTrimPosition
                * (3.0f - 2.0f * pitchTrimPosition);
            const float pitchLoopTrim = 1.0f
                - pitchTrimBlend * pitchOctaves * 0.043f;

            const float digitalReturn = applyFeedbackSaturation(loopInput, 8.0f);
            const float tapeReturn = applyFeedbackSaturation(loopInput, 2.5f);
            const float bbdReturn = applyFeedbackSaturation(loopInput, 1.5f);
            const float hifiReturn = applyFeedbackSaturation(loopInput, 4.5f);
            const float ghostReturn = applyFeedbackSaturation(loopInput, 2.0f);
            const float pitchReturn = applyFeedbackSaturation(
                loopInput * pitchLoopTrim, 2.5f);
            const float reversePitchReturn = applyFeedbackSaturation(
                loopInput * pitchLoopTrim, 2.2f);
            const float lofiReturn = applyFeedbackSaturation(loopInput, 1.35f);
            const float crystalReturn = applyFeedbackSaturation(loopInput, 6.0f);
            const float phaserReturn = applyFeedbackSaturation(
                loopInput * phaserLoopNormalisation, 2.2f);
            const float lushPitchReturn = applyFeedbackSaturation(loopInput, 2.5f);
            const float chromeTapeReturn = applyFeedbackSaturation(loopInput, 4.0f);
            const float analogReturn = applyFeedbackSaturation(loopInput, 2.2f);
            const float chaosReturn = applyFeedbackSaturation(loopInput, 2.0f);
            const float pureReverseReturn = applyFeedbackSaturation(loopInput, 2.8f);
            const float reverseChaosReturn = applyFeedbackSaturation(loopInput, 1.8f);
            const float reverseForwardReturn = applyFeedbackSaturation(loopInput, 2.8f);
            const float tapeIIReturn = applyFeedbackSaturation(loopInput, 2.8f);
            const float colourReturn = applyFeedbackSaturation(loopInput, 6.0f);
            const float twinTapeReturn = applyFeedbackSaturation(
                loopInput, 2.6f);
            const float grainReturn = applyFeedbackSaturation(
                loopInput * pitchLoopTrim, 2.4f);
            const float modeReturn = digitalReturn * digitalAmount
                                   + tapeReturn * tapeAmount
                                   + bbdReturn * bbdAmount
                                   + hifiReturn * hifiAmount
                                   + ghostReturn * ghostAmount
                                   + pitchReturn * pitchAmount
                                   + reversePitchReturn * reversePitchAmount
                                   + lofiReturn * lofiAmount
                                   + crystalReturn * crystalAmount
                                   + phaserReturn * phaserAmount
                                   + lushPitchReturn * lushPitchAmount
                                   + chromeTapeReturn * chromeTapeAmount
                                   + analogReturn * analogAmount
                                   + chaosReturn * chaosAmount
                                   + pureReverseReturn * pureReverseAmount
                                   + reverseChaosReturn * reverseChaosAmount
                                   + reverseForwardReturn * reverseForwardAmount
                                   + tapeIIReturn * tapeIIAmount
                                   + colourReturn * colourAmount
                                   + twinTapeReturn * twinTapeAmount
                                   + grainReturn * grainAmount;
            feedbackReturn[index] = applyRegenerativeFeedbackColour(
                modeReturn, normalFeedback);
            if (sequenceGateMode == 2)
                feedbackReturn[index] *= sequencerGateGain;
        }
        const std::array<float, delayChannelCount> next
        {
            delayInputL + feedbackReturn[0],
            delayInputR + feedbackReturn[1]
        };
        delayBuffer.setSample(0, writePosition, sanitiseSample(next[0], 16.0f));
        delayBuffer.setSample(1, writePosition, sanitiseSample(next[1], 16.0f));

        const float finalSpread = spread
            + twinTapeAmount * (1.0f - spread);
        const float wetMid = 0.5f * (wet[0] + wet[1]);
        const float wetSide = 0.5f * (wet[0] - wet[1]) * finalSpread;
        const std::array<float, delayChannelCount> spatialWet
        {
            wetMid + wetSide,
            wetMid - wetSide
        };
        // Normal feedback must not make the whole wet path quieter.  Only the
        // genuinely regenerative region receives fixed output compensation;
        // it is deliberately outside the loop, so it cannot shorten repeats,
        // suppress time-movement pitch effects or create compressor pumping.
        const float regenerativeAmount = juce::jmax(0.0f, feedback - 1.0f);
        const float feedbackOutputGain = 1.0f / (1.0f + regenerativeAmount);
        std::array<float, delayChannelCount> audibleWet
        {
            spatialWet[0] * feedbackOutputGain * duckGain,
            spatialWet[1] * feedbackOutputGain * duckGain
        };
        if (sequenceGateMode == 1)
        {
            audibleWet[0] *= sequencerGateGain;
            audibleWet[1] *= sequencerGateGain;
        }
        applyOutputSafety(audibleWet[0], audibleWet[1]);
        if (freezeDuration.process(wetFreeze, audibleWet[0], audibleWet[1]))
        {
            freezeExpiredGeneration.store(
                freezeGeneration.load(std::memory_order_acquire),
                std::memory_order_release);
            triggerAsyncUpdate();
        }
        const float mix = mixValue.getNextValue();
        const float outputGain = outputGainValue.getNextValue();
        const float processedL = outputGain * (inputL * (1.0f - mix) + audibleWet[0] * mix);
        const float processedR = outputGain * (inputR * (1.0f - mix) + audibleWet[1] * mix);
        const float bypass = bypassValue.getNextValue();
        output[0][sample] = sanitiseSample(processedL + (inputL - processedL) * bypass, 64.0f);
        if (activeChannelCount > 1)
            output[1][sample] = sanitiseSample(processedR + (inputR - processedR) * bypass, 64.0f);

        if (++writePosition >= delayLength)
            writePosition = 0;
    }

    if (! distortionTypeCrossfade.isSmoothing())
        previousDistortionType = currentDistortionType;
}

void AfterglowAudioProcessor::processBlockBypassed(
    juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    wetFreeze.reset();
    freezeDuration.reset();
    lastProcessBlockMs.store(
        juce::Time::getMillisecondCounter(), std::memory_order_relaxed);
    lastCallbackWasBypassed.store(true, std::memory_order_relaxed);
    processMidiControllers(midi);
    juce::AudioProcessor::processBlockBypassed(buffer, midi);
}

juce::AudioProcessorEditor* AfterglowAudioProcessor::createEditor()
{
    return new AfterglowAudioProcessorEditor(*this);
}

void AfterglowAudioProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    auto state = parameters.copyState();
    state.setProperty("editorZoomPercent", getEditorZoomPercent(), nullptr);
    (void) isSequencerColourLocked();
    state.setProperty("colourLockSuppressed",
                      colourLockSuppressed.load(std::memory_order_relaxed),
                      nullptr);
    state.setProperty("schemaVersion", stateSchemaVersion, nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destination);
}

void AfterglowAudioProcessor::setStateInformation(const void* data, int size)
{
    auto xml = getXmlFromBinary(data, size);
    if (xml == nullptr || ! xml->hasTagName(parameters.state.getType()))
        return;

    auto restored = juce::ValueTree::fromXml(*xml);
    if (! migrateStateToCurrentSchema(restored))
        return;

    if (restored.hasProperty("editorZoomPercent"))
        setEditorZoomPercent(static_cast<int>(
            restored.getProperty("editorZoomPercent")));
    restored.removeProperty("editorZoomPercent", nullptr);
    const bool suppressColourLock = static_cast<bool>(
        restored.getProperty("colourLockSuppressed", false));
    restored.removeProperty("colourLockSuppressed", nullptr);

    auto savedState = restored.createCopy();
    const auto presetPath = restored.getProperty(
        "currentPresetPath", juce::String()).toString();
    const juce::File presetFile(presetPath);
    const auto presetsDirectory = getPresetsDirectory();
    const auto presetParent = presetFile.getParentDirectory();
    if (presetFile.existsAsFile()
        && (presetParent == presetsDirectory
            || presetParent.isAChildOf(presetsDirectory)))
    {
        if (auto presetXml = juce::XmlDocument::parse(presetFile))
            if (presetXml->hasTagName(parameters.state.getType()))
            {
                auto presetState = juce::ValueTree::fromXml(*presetXml);
                if (migrateStateToCurrentSchema(presetState))
                    savedState = presetState;
            }
    }

    setSavedParameterState(savedState);
    parameters.replaceState(restored);
    colourLockSuppressed.store(suppressColourLock,
                               std::memory_order_relaxed);
    resetSequenceSelection.store(true, std::memory_order_release);
    pendingProcessingReset.store(true, std::memory_order_release);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AfterglowAudioProcessor();
}
