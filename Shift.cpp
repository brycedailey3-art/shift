// Shift v3 — pitch-step sequencer VST3 effect by j5002.
//
// No knob. Pitch only. A tempo-synced 16-step sequencer sets the
// transpose per step: each bar starts at the middle (0 semitones) and
// snaps to a whole semitone, 12 up or 12 down (2 octaves, 24 semitones).
// Under each step sits a glide knob: click turns glide on/off for that
// step, turn sets the time the pitch takes to glide to the step's
// interval. SEQ off = no pitch change (dry).
// v3: STEPS 8 shows 8 glide knobs and 8 tape-stop buttons (v2 kept 16).
// v3: tape stop has two times — Stop Time (halt) and Start Time
// (restart), each 50-1500 ms, default 300 ms.
//
// DSP: dual read-head granular pitch shifter. Two Hann-windowed heads
// sit half a window apart, both anchored to the write head, so the
// output never drifts in time. Each head's phase advances by
// (ratio - 1) / window per sample: ratio 1 freezes the phase (pure
// delay, no shift), ratio 2 sweeps the delay down one window per
// window of samples (2x speed, +12 semitones). At ratio 1.0 the
// signal passes dry, bit-exact.
// Honest latency: half the window (1024 samples, ~23 ms at 44.1 kHz).

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <cmath>
#include <functional>
#include <vector>

namespace
{
constexpr int   kNumSteps      = 16;

// v2: sticky snap for step drags. Musical intervals catch the drag:
// 0 (unison), +/-5 (fourth), +/-7 (fifth), +/-12 (octave). A raw
// value within 0.75 semitones of a target sticks to it; anything
// else rounds to the nearest whole semitone as before.
inline float snapSemitones (float v)
{
    static constexpr float targets[] = { -12.0f, -7.0f, -5.0f, 0.0f, 5.0f, 7.0f, 12.0f };
    for (float t : targets)
        if (std::fabs (v - t) <= 0.75f)
            return t;
    return std::round (v);
}
constexpr float kWindowSamples = 2048.0f; // granular window
constexpr float kBufferSeconds = 0.25f;   // delay buffer length
constexpr float kTwoPi         = 6.283185307179586f;
} // namespace

class ShiftProcessor : public juce::AudioProcessor
{
public:
    ShiftProcessor()
        : AudioProcessor (BusesProperties()
                              .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                              .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
          apvts (*this, nullptr, "STATE", createLayout())
    {
        seqOn  = apvts.getRawParameterValue ("seqon");
        stepValue = apvts.getRawParameterValue ("stepvalue");
        stepCount = apvts.getRawParameterValue ("stepcount");
        tapeTime = apvts.getRawParameterValue ("tapetime");
        tapeStart = apvts.getRawParameterValue ("tapestart");
        for (int i = 0; i < kNumSteps; ++i)
        {
            steps[i]     = apvts.getRawParameterValue ("step" + juce::String (i));
            glideOn[i]   = apvts.getRawParameterValue ("glideon" + juce::String (i));
            glideTime[i] = apvts.getRawParameterValue ("glidetime" + juce::String (i));
            tapeStop[i]  = apvts.getRawParameterValue ("tapestop" + juce::String (i));
        }
    }

    // --- Sequencer state for the editor (atomics: audio thread writes, UI reads).
    int   getCurrentStep() const { return currentStep.load(); }
    bool  isSeqOn()        const { return seqOn != nullptr && seqOn->load() > 0.5f; }
    // Step length in beats: 1/4 = 1 beat, 1/8 = 0.5, 1/16 = 0.25, 1/32 = 0.125.
    double getStepBeats() const
    {
        const int idx = stepValue != nullptr ? (int) std::round (stepValue->load()) : 2;
        const double denom = idx == 0 ? 4.0 : (idx == 1 ? 8.0 : (idx == 3 ? 32.0 : 16.0));
        return 4.0 / denom;
    }
    int getStepValueIndex() const
    {
        return stepValue != nullptr ? (int) std::round (stepValue->load()) : 2;
    }
    // Active step count: 8 or 16. Steps 8-15 stay stored but inactive at 8.
    int getStepCount() const
    {
        return (stepCount != nullptr && (int) std::round (stepCount->load()) == 0) ? 8 : 16;
    }
    int getStepCountIndex() const
    {
        return stepCount != nullptr ? (int) std::round (stepCount->load()) : 1;
    }
    // v2 tape stop: step i halts the tape when on; the knob time is
    // how long the halt takes.
    bool  getTapeStop (int i) const
    {
        return i >= 0 && i < kNumSteps && tapeStop[i] != nullptr && tapeStop[i]->load() > 0.5f;
    }
    float getTapeTimeMs() const
    {
        return tapeTime != nullptr ? tapeTime->load() : 300.0f;
    }
    // v3: Start Time — how long the tape takes to reach full speed
    // when it restarts after a stop. Same range/default as Stop Time.
    float getTapeStartMs() const
    {
        return tapeStart != nullptr ? tapeStart->load() : 300.0f;
    }

    // Transpose of step i in semitones, snapped to a whole semitone.
    float getStepSemitones (int i) const
    {
        if (i < 0 || i >= kNumSteps || steps[i] == nullptr)
            return 0.0f;
        return std::round (steps[i]->load());
    }
    bool  getGlideOn (int i) const
    {
        return i >= 0 && i < kNumSteps && glideOn[i] != nullptr && glideOn[i]->load() > 0.5f;
    }
    float getGlideTimeMs (int i) const
    {
        return (i >= 0 && i < kNumSteps && glideTime[i] != nullptr) ? glideTime[i]->load() : 120.0f;
    }

    void prepareToPlay (double sampleRate, int) override
    {
        sr = (float) sampleRate;

        bufferSize = (int) std::ceil (sampleRate * kBufferSeconds) + 4;
        for (auto& line : delayLines)
        {
            line.assign ((size_t) bufferSize, 0.0f);
        }
        writePos = 0;
        phaseA = 0.0f;
        curSt = 0.0f;
        tapeSpeed = 1.0f;
        tapeRamping = false;
        lastStep = -1;
        gliding = false;
        glidePos = 0;
        glideTotal = 1;

        fallbackBeats = 0.0;
        currentStep.store (0);

        // Half the window: the average delay of the read heads.
        setLatencySamples ((int) (kWindowSamples * 0.5f));
    }

    void releaseResources() override {}

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override
    {
        auto out = layouts.getMainOutputChannelSet();
        return (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo())
               && out == layouts.getMainInputChannelSet();
    }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;

        const int numChannels = getTotalNumOutputChannels();
        const int numSamples  = buffer.getNumSamples();

        for (auto i = getTotalNumInputChannels(); i < numChannels; ++i)
            buffer.clear (i, 0, numSamples);

        // --- Sequencer step: host playhead PPQ when the transport plays,
        // else advance by sample count at the last known BPM (default 120).
        const int step = updateStep (numSamples);
        currentStep.store (step);

        const bool seqOnNow = isSeqOn();
        if (seqOnNow && step != lastStep)
        {
            const float targetSt = getStepSemitones (step);
            if (getGlideOn (step))
            {
                // Glide: ramp the semitones from the current value to
                // the step's value over this step's glide time.
                glideStartSt = curSt;
                glideTargetSt = targetSt;
                glideTotal = juce::jmax (1, (int) std::round (getGlideTimeMs (step) * sr / 1000.0f));
                glidePos = 0;
                gliding = true;
            }
            else
            {
                curSt = targetSt;
                gliding = false;
            }
            // v3 tape stop: a step with tape stop ramps the tape speed
            // to a halt over the Stop Time; a plain step ramps it back
            // up over the Start Time, so the tape restarts at the
            // next step.
            if (getTapeStop (step))
                startTapeRamp (0.0f, getTapeTimeMs());
            else if (tapeSpeed < 1.0f || tapeRamping)
                startTapeRamp (1.0f, getTapeStartMs());
            lastStep = step;
        }
        else if (! seqOnNow)
        {
            // SEQ off: dry, and the pitch resets so re-enabling starts clean.
            curSt = 0.0f;
            gliding = false;
            tapeSpeed = 1.0f;
            tapeRamping = false;
        }

        float* outL = buffer.getWritePointer (0);
        float* outR = numChannels > 1 ? buffer.getWritePointer (1) : nullptr;

        for (int i = 0; i < numSamples; ++i)
        {
            if (seqOnNow && gliding)
            {
                ++glidePos;
                const float t = juce::jmin (1.0f, (float) glidePos / (float) glideTotal);
                curSt = glideStartSt + (glideTargetSt - glideStartSt) * t;
                if (t >= 1.0f)
                    gliding = false;
            }
            // v2 tape stop: the speed ramp runs per sample. The pitch
            // ratio is the step transpose times the tape speed, so the
            // pitch falls as the tape halts (and rises as it restarts).
            if (tapeRamping)
            {
                ++tapeRampPos;
                const float t = juce::jmin (1.0f, (float) tapeRampPos / (float) tapeRampTotal);
                tapeSpeed = tapeRampStart + (tapeRampTarget - tapeRampStart) * t;
                if (t >= 1.0f)
                    tapeRamping = false;
            }
            const float ratio = seqOnNow ? std::pow (2.0f, curSt / 12.0f) * tapeSpeed : 1.0f;

            const float dryL = outL[i];
            const float dryR = outR != nullptr ? outR[i] : dryL;

            // Always feed the lines so they stay warm for the next shift.
            delayLines[0][(size_t) writePos] = dryL;
            if (outR != nullptr)
                delayLines[1][(size_t) writePos] = dryR;

            if (ratio != 1.0f)
            {
                // Heads advance by (ratio - 1) / window per sample.
                phaseA += (ratio - 1.0f) / kWindowSamples;
                if (phaseA >= 1.0f) phaseA -= 1.0f;
                if (phaseA < 0.0f)  phaseA += 1.0f;
                float phaseB = phaseA + 0.5f;
                if (phaseB >= 1.0f) phaseB -= 1.0f;

                const float winA = 0.5f - 0.5f * std::cos (kTwoPi * phaseA);
                const float winB = 0.5f - 0.5f * std::cos (kTwoPi * phaseB);
                const float posA = wrapPos ((float) writePos - kWindowSamples + phaseA * kWindowSamples);
                const float posB = wrapPos ((float) writePos - kWindowSamples + phaseB * kWindowSamples);

                outL[i] = readInterp (delayLines[0], posA) * winA
                        + readInterp (delayLines[0], posB) * winB;
                if (outR != nullptr)
                    outR[i] = readInterp (delayLines[1], posA) * winA
                            + readInterp (delayLines[1], posB) * winB;
            }
            // ratio == 1.0: dry already in place, bit-exact.

            // v2 tape stop: the output fades with the tape speed, so a
            // halted tape goes silent instead of sustaining a grain.
            // tapeSpeed is exactly 1.0 when SEQ is off, so the dry
            // bypass stays bit-exact.
            if (seqOnNow)
            {
                outL[i] *= tapeSpeed;
                if (outR != nullptr)
                    outR[i] *= tapeSpeed;
            }

            if (++writePos >= bufferSize)
                writePos = 0;
        }
    }

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    const juce::String getName() const override { return "Shift v3"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override
    {
        if (auto xml = apvts.copyState().createXml())
            copyXmlToBinary (*xml, destData);
    }

    void setStateInformation (const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary (data, size))
            if (xml->hasTagName (apvts.state.getType()))
                apvts.replaceState (juce::ValueTree::fromXml (*xml));
    }

    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;
        layout.add (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID { "seqon", 1 }, "Seq", true));
        layout.add (std::make_unique<juce::AudioParameterChoice> (
            juce::ParameterID { "stepvalue", 1 }, "Rate",
            juce::StringArray { "1/4", "1/8", "1/16", "1/32" }, 2));
        layout.add (std::make_unique<juce::AudioParameterChoice> (
            juce::ParameterID { "stepcount", 1 }, "Steps",
            juce::StringArray { "8", "16" }, 1));
        // v2 tape stop: one on/off per step, one time knob (50-1500 ms).
        // v3 adds a Start Time knob: same range, same default 300 ms.
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { "tapetime", 1 }, "Tape Time",
            juce::NormalisableRange<float> (50.0f, 1500.0f, 1.0f), 300.0f));
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { "tapestart", 1 }, "Tape Start",
            juce::NormalisableRange<float> (50.0f, 1500.0f, 1.0f), 300.0f));
        for (int i = 0; i < kNumSteps; ++i)
        {
            layout.add (std::make_unique<juce::AudioParameterBool> (
                juce::ParameterID { "tapestop" + juce::String (i), 1 },
                "Tape Stop " + juce::String (i + 1), false));
            // -12..+12 semitones, stepped by 1 (sticky to whole semitones).
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { "step" + juce::String (i), 1 },
                "Step " + juce::String (i + 1),
                juce::NormalisableRange<float> (-12.0f, 12.0f, 1.0f), 0.0f));
            layout.add (std::make_unique<juce::AudioParameterBool> (
                juce::ParameterID { "glideon" + juce::String (i), 1 },
                "Glide " + juce::String (i + 1), false));
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { "glidetime" + juce::String (i), 1 },
                "Glide Time " + juce::String (i + 1),
                juce::NormalisableRange<float> (0.0f, 1000.0f, 1.0f), 120.0f));
        }
        return layout;
    }

    // Returns the step for this block (0-15). Never crashes on a null playhead.
    int updateStep (int numSamples)
    {
        double ppq = -1.0;
        bool playing = false;
        double bpm = 120.0;

        if (auto* playHead = getPlayHead())
        {
            if (auto pos = playHead->getPosition())
            {
                if (pos->getPpqPosition().hasValue())
                    ppq = *pos->getPpqPosition();
                playing = pos->getIsPlaying(); // plain bool in JUCE 8
                if (pos->getBpm().hasValue())
                    bpm = *pos->getBpm();
            }
        }
        if (bpm <= 0.0)
            bpm = 120.0;
        lastBpm = bpm;

        double beats = 0.0;
        if (ppq >= 0.0 && playing)
        {
            // Host transport plays: lock to the host grid, keep fallback in sync.
            beats = ppq;
            fallbackBeats = ppq;
        }
        else
        {
            // No playhead, or transport stopped: advance by sample count.
            fallbackBeats += (double) numSamples * bpm / (60.0 * (double) sr);
            beats = fallbackBeats;
        }

        int step = (int) std::floor (beats / getStepBeats()) % getStepCount();
        if (step < 0)
            step += kNumSteps;
        return step;
    }

    // Wraps a read position into [0, bufferSize).
    float wrapPos (float pos) const
    {
        while (pos < 0.0f)
            pos += (float) bufferSize;
        while (pos >= (float) bufferSize)
            pos -= (float) bufferSize;
        return pos;
    }

    // Linear-interpolated read at a (wrapped) fractional position.
    static float readInterp (const std::vector<float>& line, float pos)
    {
        const int size = (int) line.size();
        const int i0 = (int) pos;
        const int i1 = i0 + 1 < size ? i0 + 1 : 0;
        const float frac = pos - (float) i0;
        return line[(size_t) i0] * (1.0f - frac) + line[(size_t) i1] * frac;
    }

    // Linear ramp of the tape speed from its current value to the
    // target over ms milliseconds.
    void startTapeRamp (float target, float ms)
    {
        tapeRampStart = tapeSpeed;
        tapeRampTarget = target;
        tapeRampTotal = juce::jmax (1, (int) std::round (ms * sr / 1000.0f));
        tapeRampPos = 0;
        tapeRamping = true;
    }

    std::atomic<float>* seqOn = nullptr;
    std::atomic<float>* stepValue = nullptr;
    std::atomic<float>* stepCount = nullptr;
    std::atomic<float>* tapeTime = nullptr;
    std::atomic<float>* tapeStart = nullptr;
    std::array<std::atomic<float>*, kNumSteps> steps {};
    std::array<std::atomic<float>*, kNumSteps> glideOn {};
    std::array<std::atomic<float>*, kNumSteps> glideTime {};
    std::array<std::atomic<float>*, kNumSteps> tapeStop {};
    std::atomic<int> currentStep { 0 };
    double lastBpm = 120.0;
    double fallbackBeats = 0.0;

    float sr = 44100.0f;
    std::array<std::vector<float>, 2> delayLines;
    int bufferSize = 0;
    int writePos = 0;
    float phaseA = 0.0f; // shared by both channels (stable stereo image)

    float curSt = 0.0f;  // current transpose in semitones (glide moves this)
    int lastStep = -1;
    // v2 tape stop: 1.0 = full speed, 0.0 = halted.
    float tapeSpeed = 1.0f;
    float tapeRampStart = 1.0f;
    float tapeRampTarget = 1.0f;
    int tapeRampPos = 0;
    int tapeRampTotal = 1;
    bool tapeRamping = false;
    bool gliding = false;
    float glideStartSt = 0.0f;
    float glideTargetSt = 0.0f;
    int glideTotal = 1;
    int glidePos = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ShiftProcessor)
};

//==============================================================================
// Editor: 16-step bipolar grid on top, one glide knob under each step,
// SEQ + RATE + STEPS row at the bottom. Dark, 3 grays + 1 accent.
// Labels that earn their place only.
// setSize() is called LAST in the constructor (Boom808 no-UI lesson:
// setSize fires resized() at once, so every child must exist first).

class ShiftLookAndFeel : public juce::LookAndFeel_V4
{
public:
    static constexpr juce::uint32 kAccent = 0xff4dd8ff; // the one accent colour

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float rotaryStartAngle, float rotaryEndAngle,
                           juce::Slider& slider) override
    {
        // Glide knobs carry a "glideOn" property (1/0): accent arc when
        // glide is on for that step, grey when off.
        const juce::var prop = slider.getProperties()["glideOn"];
        const bool glideOn = prop.isVoid() || (int) prop != 0;

        const float cx = x + width * 0.5f;
        const float cy = y + height * 0.5f;
        const float radius = juce::jmin (width, height) * 0.5f - 3.0f;

        // Knob body.
        g.setColour (juce::Colour (0xff2a2a2a));
        g.fillEllipse (cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);
        g.setColour (juce::Colour (0xff555555));
        g.drawEllipse (cx - radius, cy - radius, radius * 2.0f, radius * 2.0f, 1.5f);

        // Track arc (grey) + value arc (accent when on, grey when off).
        juce::Path trackArc, valueArc;
        trackArc.addCentredArc (cx, cy, radius + 2.0f, radius + 2.0f, 0.0f,
                                rotaryStartAngle, rotaryEndAngle, true);
        g.setColour (juce::Colour (0xff3a3a3a));
        g.strokePath (trackArc, juce::PathStrokeType (2.5f));

        const float valueAngle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);
        valueArc.addCentredArc (cx, cy, radius + 2.0f, radius + 2.0f, 0.0f,
                                rotaryStartAngle, valueAngle, true);
        g.setColour (glideOn ? juce::Colour (kAccent) : juce::Colour (0xff555555));
        g.strokePath (valueArc, juce::PathStrokeType (2.5f));

        // Pointer line from centre to the value angle.
        const float px = cx + std::sin (valueAngle) * (radius - 4.0f);
        const float py = cy - std::cos (valueAngle) * (radius - 4.0f);
        g.setColour (glideOn ? juce::Colour (kAccent) : juce::Colour (0xff888888));
        g.drawLine (cx, cy, px, py, 2.0f);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& button,
                               const juce::Colour&, bool, bool) override
    {
        const bool on = button.getToggleState();
        g.setColour (on ? juce::Colour (kAccent) : juce::Colour (0xff2a2a2a));
        g.fillRoundedRectangle (button.getLocalBounds().toFloat(), 4.0f);
        g.setColour (juce::Colour (0xff555555));
        g.drawRoundedRectangle (button.getLocalBounds().toFloat(), 4.0f, 1.0f);
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& button,
                         bool, bool) override
    {
        g.setColour (button.getToggleState() ? juce::Colour (0xff161616)
                                            : juce::Colour (0xffe8e8e8));
        g.setFont (juce::Font (16.0f, juce::Font::bold));
        g.drawFittedText (button.getButtonText(), button.getLocalBounds(),
                          juce::Justification::centred, 1);
    }
};

// One glide knob per step: a small rotary. Click (no drag) toggles
// glide on/off for its step; drag sets the glide time in ms.
class GlideKnob : public juce::Slider
{
public:
    GlideKnob()
    {
        setSliderStyle (juce::Slider::RotaryVerticalDrag);
        setRange (0.0, 1000.0, 1.0);
        setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        setRotaryParameters (-2.356f, 2.356f, true); // -135deg .. +135deg
        setTextValueSuffix (" ms");
    }

    std::function<void()> onToggle;
    // v2: a drag also enables glide for the step. Turning the knob
    // only changed the time before, so glide stayed off and the knob
    // did nothing audible. Click still toggles (to turn it off).
    std::function<void()> onDrag;

    void mouseDown (const juce::MouseEvent& e) override
    {
        downPos = e.getPosition();
        downTime = juce::Time::getMillisecondCounter();
        Slider::mouseDown (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        Slider::mouseDrag (e);
        if (onDrag)
            onDrag();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        Slider::mouseUp (e);
        const bool wasClick = e.getPosition().getDistanceFrom (downPos) < 4
            && juce::Time::getMillisecondCounter() - downTime < 400;
        if (wasClick && onToggle)
            onToggle();
    }

private:
    juce::Point<int> downPos;
    juce::uint32 downTime = 0;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlideKnob)
};

// 16-column bipolar step grid: bars start at the middle (0 semitones)
// and grow up (+12) or down (-12). Drag up/down in a column to set
// that step; drag across columns to draw several steps. Values snap
// to whole semitones. Playing step highlights.
class PitchGrid : public juce::Component
{
public:
    explicit PitchGrid (ShiftProcessor& p) : processor (p) {}

    void paint (juce::Graphics& g) override
    {
        const int w = getWidth();
        const int h = getHeight();
        const int numSteps = processor.getStepCount();
        const float colW = (float) w / (float) numSteps;
        const int current = processor.getCurrentStep();
        const bool seqOn = processor.isSeqOn();
        const float cy = (float) h * 0.5f;

        g.fillAll (juce::Colour (0xff161616));

        // v2: every column reads as a cell — alternating backgrounds
        // plus a divider at each boundary — so the step under the
        // mouse is always visible, even at 0 (no bar).
        for (int i = 0; i < numSteps; ++i)
        {
            const float x0 = (float) i * colW;
            if (i % 2 == 0)
            {
                g.setColour (juce::Colour (0xff1e1e1e));
                g.fillRect (x0, 0.0f, colW, (float) h);
            }
            g.setColour (juce::Colour (0xff2c2c2c));
            g.fillRect (x0, 0.0f, 1.0f, (float) h);
        }

        // Centre line (0 semitones).
        g.setColour (juce::Colour (0xff555555));
        g.fillRect (0.0f, cy - 1.0f, (float) w, 2.0f);

        for (int i = 0; i < numSteps; ++i)
        {
            const float st = processor.getStepSemitones (i);
            const float x = (float) i * colW + 2.0f;
            const float bw = colW - 4.0f;
            const float barH = std::fabs (st) / 12.0f * (float) h * 0.5f;
            const float top = st >= 0.0f ? cy - barH : cy;

            // v2: a 0 step draws no bar, so mark it with a dot on
            // the centre line instead of leaving the cell blank.
            if (st == 0.0f)
            {
                g.setColour (juce::Colour (ShiftLookAndFeel::kAccent));
                g.fillEllipse (x + bw * 0.5f - 3.0f, cy - 3.0f, 6.0f, 6.0f);
            }

            // Filled part (accent).
            g.setColour (juce::Colour (ShiftLookAndFeel::kAccent));
            g.fillRect (x, top, bw, juce::jmax (0.0f, barH));

            // Semitone number inside the bar near the tip (dark on accent).
            if (std::fabs (st) >= 1.0f && barH >= 14.0f)
            {
                g.setColour (juce::Colour (0xff161616));
                g.setFont (juce::Font (11.0f, juce::Font::bold));
                const juce::String txt = (st > 0.0f ? "+" : "")
                    + juce::String ((int) st);
                const int ty = (int) (st >= 0.0f ? top : top + barH - 14.0f);
                g.drawFittedText (txt, (int) x, ty, (int) bw, 14,
                                  juce::Justification::centred, 1);
            }

            // Playing step: white top edge + brighter column.
            if (seqOn && i == current)
            {
                g.setColour (juce::Colour (0xffffffff));
                g.fillRect (x, 0.0f, bw, 3.0f);
                g.setColour (juce::Colour (0x33ffffff));
                g.fillRect (x, 0.0f, bw, (float) h);
            }
        }

        // v2: the column under the mouse lights up, so the step being
        // clicked is visible before the click lands.
        if (hoverColumn >= 0 && hoverColumn < numSteps)
        {
            g.setColour (juce::Colour (0x22ffffff));
            g.fillRect ((float) hoverColumn * colW, 0.0f, colW, (float) h);
            g.setColour (juce::Colour (0xff666666));
            g.drawRect ((float) hoverColumn * colW, 0.0f, colW, (float) h, 1.0f);
        }
    }

    // Test hook: set the hover column directly (the unit test proves
    // the highlight paints without faking mouse events).
    void setHoverColumn (int c) { hoverColumn = c; repaint(); }
    int getHoverColumn() const { return hoverColumn; }

    void mouseDown (const juce::MouseEvent& e) override { updateHover (e); setStepFromMouse (e); }
    void mouseDrag (const juce::MouseEvent& e) override { updateHover (e); setStepFromMouse (e); }
    void mouseMove (const juce::MouseEvent& e) override { updateHover (e); }
    void mouseExit (const juce::MouseEvent&) override
    {
        if (hoverColumn != -1)
        {
            hoverColumn = -1;
            repaint();
        }
    }

private:
    void updateHover (const juce::MouseEvent& e)
    {
        const int numSteps = processor.getStepCount();
        const int c = juce::jlimit (0, numSteps - 1, (int) (e.x / (getWidth() / (float) numSteps)));
        if (c != hoverColumn)
        {
            hoverColumn = c;
            repaint();
        }
    }

    void setStepFromMouse (const juce::MouseEvent& e)
    {
        const int numSteps = processor.getStepCount();
        const int i = juce::jlimit (0, numSteps - 1, (int) (e.x / (getWidth() / (float) numSteps)));
        // Top of the grid is +12, bottom is -12, middle is 0; v2 snap
        // pulls the drag to 0, +/-5, +/-7, +/-12 when it comes close.
        const float raw = (0.5f - (float) e.y / (float) juce::jmax (1, getHeight())) * 24.0f;
        const float v = juce::jlimit (-12.0f, 12.0f, snapSemitones (raw));
        if (auto* param = processor.apvts.getParameter ("step" + juce::String (i)))
            param->setValueNotifyingHost ((v + 12.0f) / 24.0f);
        repaint();
    }

    int hoverColumn = -1;
    ShiftProcessor& processor;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PitchGrid)
};

class ShiftEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit ShiftEditor (ShiftProcessor& p)
        : AudioProcessorEditor (p), processor (p), grid (p)
    {
        setLookAndFeel (&lookAndFeel);

        nameLabel.setText ("SHIFT", juce::dontSendNotification);
        nameLabel.setFont (juce::Font (28.0f, juce::Font::bold));
        nameLabel.setColour (juce::Label::textColourId, juce::Colour (0xffe8e8e8));
        nameLabel.setJustificationType (juce::Justification::centred);
        addAndMakeVisible (nameLabel);

        addAndMakeVisible (grid);

        // v2 tape stop: a bar of 16 buttons under the grid, one per
        // step, lit when that step halts the tape. The time knob sets
        // how long the halt takes.
        tapeLabel.setText ("TAPE", juce::dontSendNotification);
        tapeLabel.setFont (juce::Font (13.0f, juce::Font::bold));
        tapeLabel.setColour (juce::Label::textColourId, juce::Colour (0xffe8e8e8));
        tapeLabel.setJustificationType (juce::Justification::left);
        addAndMakeVisible (tapeLabel);

        for (int i = 0; i < 16; ++i)
        {
            tapeButtons[i].setClickingTogglesState (true);
            tapeButtons[i].setLookAndFeel (&lookAndFeel);
            addAndMakeVisible (tapeButtons[i]);
            tapeAttachments[i] =
                std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
                    processor.apvts, "tapestop" + juce::String (i), tapeButtons[i]);
        }

        tapeKnob.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        tapeKnob.setRange (50.0, 1500.0, 1.0);
        tapeKnob.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        tapeKnob.setRotaryParameters (-2.356f, 2.356f, true);
        tapeKnob.setTextValueSuffix (" ms");
        tapeKnob.setPopupDisplayEnabled (true, true, this);
        tapeKnob.setLookAndFeel (&lookAndFeel);
        tapeKnob.setName ("TapeStop");
        addAndMakeVisible (tapeKnob);
        tapeTimeAttachment =
            std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
                processor.apvts, "tapetime", tapeKnob);

        // v3: Start Time knob — how long the tape takes to reach full
        // speed when it restarts. Same range as Stop Time.
        stopLabel.setText ("STOP", juce::dontSendNotification);
        stopLabel.setFont (juce::Font (10.0f, juce::Font::bold));
        stopLabel.setColour (juce::Label::textColourId, juce::Colour (0xffe8e8e8));
        stopLabel.setJustificationType (juce::Justification::left);
        addAndMakeVisible (stopLabel);

        startLabel.setText ("START", juce::dontSendNotification);
        startLabel.setFont (juce::Font (10.0f, juce::Font::bold));
        startLabel.setColour (juce::Label::textColourId, juce::Colour (0xffe8e8e8));
        startLabel.setJustificationType (juce::Justification::left);
        addAndMakeVisible (startLabel);

        startKnob.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        startKnob.setRange (50.0, 1500.0, 1.0);
        startKnob.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        startKnob.setRotaryParameters (-2.356f, 2.356f, true);
        startKnob.setTextValueSuffix (" ms");
        startKnob.setPopupDisplayEnabled (true, true, this);
        startKnob.setLookAndFeel (&lookAndFeel);
        startKnob.setName ("TapeStart");
        addAndMakeVisible (startKnob);
        startTimeAttachment =
            std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
                processor.apvts, "tapestart", startKnob);

        glideLabel.setText ("GLIDE", juce::dontSendNotification);
        glideLabel.setFont (juce::Font (13.0f, juce::Font::bold));
        glideLabel.setColour (juce::Label::textColourId, juce::Colour (0xffe8e8e8));
        glideLabel.setJustificationType (juce::Justification::left);
        addAndMakeVisible (glideLabel);

        for (int i = 0; i < 16; ++i)
        {
            glideKnobs[i].setLookAndFeel (&lookAndFeel);
            glideKnobs[i].setPopupDisplayEnabled (true, true, this);
            glideKnobs[i].getProperties().set ("glideOn", 0);
            glideKnobs[i].onToggle = [this, i]
            {
                if (auto* param = processor.apvts.getParameter ("glideon" + juce::String (i)))
                    param->setValueNotifyingHost (processor.getGlideOn (i) ? 0.0f : 1.0f);
            };
            // v2: turning the knob turns glide on for its step.
            glideKnobs[i].onDrag = [this, i]
            {
                if (! processor.getGlideOn (i))
                    if (auto* param = processor.apvts.getParameter ("glideon" + juce::String (i)))
                        param->setValueNotifyingHost (1.0f);
            };
            addAndMakeVisible (glideKnobs[i]);
            glideTimeAttachments[i] =
                std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
                    processor.apvts, "glidetime" + juce::String (i), glideKnobs[i]);
        }

        seqButton.setButtonText ("SEQ");
        seqButton.setClickingTogglesState (true);
        seqButton.setLookAndFeel (&lookAndFeel);
        addAndMakeVisible (seqButton);
        seqAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
            processor.apvts, "seqon", seqButton);

        rateLabel.setText ("RATE", juce::dontSendNotification);
        rateLabel.setFont (juce::Font (16.0f, juce::Font::bold));
        rateLabel.setColour (juce::Label::textColourId, juce::Colour (0xffe8e8e8));
        rateLabel.setJustificationType (juce::Justification::centred);
        addAndMakeVisible (rateLabel);

        static const char* rateNames[4] = { "1/4", "1/8", "1/16", "1/32" };
        for (int i = 0; i < 4; ++i)
        {
            rateButtons[i].setButtonText (rateNames[i]);
            rateButtons[i].setClickingTogglesState (false);
            rateButtons[i].setLookAndFeel (&lookAndFeel);
            rateButtons[i].onClick = [this, i]
            {
                // Choice params are normalised: index / (numChoices - 1).
                if (auto* param = processor.apvts.getParameter ("stepvalue"))
                    param->setValueNotifyingHost ((float) i / 3.0f);
            };
            addAndMakeVisible (rateButtons[i]);
        }

        stepsLabel.setText ("STEPS", juce::dontSendNotification);
        stepsLabel.setFont (juce::Font (16.0f, juce::Font::bold));
        stepsLabel.setColour (juce::Label::textColourId, juce::Colour (0xffe8e8e8));
        stepsLabel.setJustificationType (juce::Justification::centred);
        addAndMakeVisible (stepsLabel);

        for (int i = 0; i < 2; ++i)
        {
            stepsButtons[i].setButtonText (i == 0 ? "8" : "16");
            stepsButtons[i].setClickingTogglesState (false);
            stepsButtons[i].setLookAndFeel (&lookAndFeel);
            stepsButtons[i].onClick = [this, i]
            {
                if (auto* param = processor.apvts.getParameter ("stepcount"))
                    param->setValueNotifyingHost ((float) i);
            };
            addAndMakeVisible (stepsButtons[i]);
        }

        startTimer (30);

        // LAST: setSize fires resized() at once.
        setSize (420, 452);
    }

    ~ShiftEditor() override
    {
        stopTimer();
        tapeKnob.setLookAndFeel (nullptr);
        startKnob.setLookAndFeel (nullptr);
        for (auto& k : glideKnobs)
            k.setLookAndFeel (nullptr);
        seqButton.setLookAndFeel (nullptr);
        for (auto& b : rateButtons)
            b.setLookAndFeel (nullptr);
        for (auto& b : stepsButtons)
            b.setLookAndFeel (nullptr);
        setLookAndFeel (nullptr);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff161616));
    }

    // Test hook: run one timer tick now (the unit test proves the
    // STEPS relayout without waiting on the message loop).
    void runTimerTickForTest() { timerCallback(); }

    void resized() override
    {
        nameLabel.setBounds (0, 16, getWidth(), 34);
        grid.setBounds (20, 58, getWidth() - 40, 220);
        // v3 tape band, joined to the bottom of the grid. The band
        // follows the step count: 8 steps means 8 tape buttons and
        // 8 glide knobs, spaced across the same width. v2 laid out
        // 16 always, so the count stayed at 16 when STEPS went to 8.
        const int numSteps = processor.getStepCount();
        const float colW = (float) (getWidth() - 40) / (float) numSteps;
        for (int i = 0; i < 16; ++i)
        {
            const bool active = i < numSteps;
            tapeButtons[i].setVisible (active);
            glideKnobs[i].setVisible (active);
            if (active)
            {
                tapeButtons[i].setBounds (20 + (int) std::round ((float) i * colW) + 1, 282, 22, 18);
                glideKnobs[i].setBounds (20 + (int) std::round ((float) i * colW) + 1, 358, 22, 34);
            }
        }
        tapeLabel.setBounds (20, 308, 44, 16);
        stopLabel.setBounds (66, 313, 32, 12);
        tapeKnob.setBounds (100, 302, 22, 34);
        startLabel.setBounds (128, 313, 38, 12);
        startKnob.setBounds (170, 302, 22, 34);
        glideLabel.setBounds (20, 342, 60, 14);
        seqButton.setBounds (20, 404, 64, 36);
        rateLabel.setBounds (88, 404, 44, 36);
        for (int i = 0; i < 4; ++i)
            rateButtons[i].setBounds (136 + i * 42, 404, 40, 36);
        stepsLabel.setBounds (306, 404, 48, 36);
        for (int i = 0; i < 2; ++i)
            stepsButtons[i].setBounds (356 + i * 30, 404, 28, 36);
    }

private:
    void timerCallback() override
    {
        grid.repaint();
        // v3: STEPS changes the column count, so relay out the tape
        // band and the glide knobs when it moves. resized() only
        // fires on a window resize, which is why v2 kept 16.
        const int stepsNow = processor.getStepCount();
        if (stepsNow != lastStepCount)
        {
            lastStepCount = stepsNow;
            resized();
        }
        // RATE / STEPS segmented controls follow their parameters.
        const int rateIdx = processor.getStepValueIndex();
        for (int i = 0; i < 4; ++i)
            rateButtons[i].setToggleState (i == rateIdx, juce::dontSendNotification);
        const int stepsIdx = processor.getStepCountIndex();
        for (int i = 0; i < 2; ++i)
            stepsButtons[i].setToggleState (i == stepsIdx, juce::dontSendNotification);
        // Glide knobs show accent when their step's glide is on.
        for (int i = 0; i < 16; ++i)
        {
            const int on = processor.getGlideOn (i) ? 1 : 0;
            const juce::var existing = glideKnobs[i].getProperties()["glideOn"];
            if (existing.isVoid() || (int) existing != on)
            {
                glideKnobs[i].getProperties().set ("glideOn", on);
                glideKnobs[i].repaint();
            }
        }
    }

    ShiftProcessor& processor;
    ShiftLookAndFeel lookAndFeel; // declared first: destroyed last
    juce::Label nameLabel, glideLabel, rateLabel, stepsLabel, tapeLabel, stopLabel, startLabel;
    PitchGrid grid;
    std::array<juce::TextButton, 16> tapeButtons;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 16> tapeAttachments;
    juce::Slider tapeKnob;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> tapeTimeAttachment;
    juce::Slider startKnob;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> startTimeAttachment;
    int lastStepCount = -1; // v3: relay out when STEPS changes
    std::array<GlideKnob, 16> glideKnobs;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 16> glideTimeAttachments;
    juce::TextButton seqButton;
    std::array<juce::TextButton, 4> rateButtons;
    std::array<juce::TextButton, 2> stepsButtons;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> seqAttachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ShiftEditor)
};

juce::AudioProcessorEditor* ShiftProcessor::createEditor()
{
    return new ShiftEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ShiftProcessor();
}
