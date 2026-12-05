// ShiftUnitTest — direct editor test for Shift v3 (no VST3 host).
// Usage: ShiftUnitTest <proof-8.png> <proof-16.png>
//
// Constructs ShiftProcessor + ShiftEditor directly (includes Shift.cpp),
// then checks the v1 UI contract:
//   1. Editor opens at 420 x 420.
//   2. 16 glide knobs present, 7 buttons visible (SEQ + 4 RATE + 2 STEPS).
//   3. Calling a glide knob's onToggle flips its glideon parameter.
//   4. Setting step 5 to +7 reads back as +7 semitones.
//   5. v2 sticky snap: drags catch 0, +/-5, +/-7, +/-12.
//   6. v2 grid: alternating column backgrounds, dividers, zero dots,
//      and a hover highlight on the column under the mouse.
//   7. v2 tape stop: 16 lit buttons under the grid, a time knob, and
//      the DSP halt (loud -> quiet -> loud across a stop step).
//   8. v2 glide knob: a drag turns glide on (the v1 bug).
//   9. v3 STEPS: 8 steps shows 8 glide knobs + 8 tape buttons, spaced
//      across the full width (v2 kept 16); 16 steps restores 16.
//  10. v3 tape start: a Start Time knob (50-1500 ms, default 300 ms),
//      and the DSP restart ramps over the Start Time while the halt
//      ramps over the Stop Time.
// Saves a PNG snapshot of the editor at 8 steps and at 16 steps.

#include "../Shift.cpp"

#include <juce_gui_extra/juce_gui_extra.h>

#include <cstdio>

namespace
{
void saveSnapshot (juce::Component* comp, const juce::String& path)
{
    juce::Image shot = comp->createComponentSnapshot (comp->getLocalBounds(), true, 1.0f);
    juce::FileOutputStream out { juce::File (path) };
    if (out.openedOk())
    {
        juce::PNGImageFormat fmt;
        fmt.writeImageToStream (shot, out);
        std::printf ("SNAPSHOT: %s (%d x %d)\n", path.toRawUTF8(), shot.getWidth(), shot.getHeight());
    }
    else
    {
        std::printf ("FAIL: could not write %s\n", path.toRawUTF8());
    }
}
} // namespace

class UnitTestApp : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "ShiftUnitTest"; }
    const juce::String getApplicationVersion() override { return "1.0.0"; }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise (const juce::String&) override
    {
        auto args = getCommandLineParameterArray();
        if (args.size() < 2)
        {
            std::printf ("USAGE: ShiftUnitTest <proof-8.png> <proof-16.png>\n");
            quit();
            return;
        }

        bool ok = true;
        auto check = [&] (bool cond, const char* label)
        {
            std::printf ("UI %s -> %s\n", label, cond ? "PASS" : "FAIL");
            ok &= cond;
        };

        ShiftProcessor processor;
        processor.prepareToPlay (44100.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
        if (editor == nullptr)
        {
            std::printf ("FAIL: createEditor returned null (no UI)\n");
            quit();
            return;
        }

        // 1. Editor size.
        check (editor->getWidth() == 420 && editor->getHeight() == 452,
               "editor size 420x452");

        // 2. 16 glide knobs + 7 buttons.
        int knobs = 0, buttons = 0;
        GlideKnob* knob3 = nullptr;
        int knobIndex = 0;
        for (auto* c : editor->getChildren())
        {
            if (auto* k = dynamic_cast<GlideKnob*> (c))
            {
                ++knobs;
                if (knobIndex == 3)
                    knob3 = k;
                ++knobIndex;
            }
            if (auto* b = dynamic_cast<juce::TextButton*> (c))
                if (b->isVisible())
                    ++buttons;
        }
        check (knobs == 16, "16 glide knobs present");
        check (buttons == 23, "23 buttons visible (SEQ + RATE + STEPS + 16 tape)");
        check (knob3 != nullptr && knob3->onToggle != nullptr, "glide knob 4 has a toggle");

        // 3. onToggle flips the glideon parameter.
        if (knob3 != nullptr && knob3->onToggle != nullptr)
        {
            auto* glideParam = processor.apvts.getRawParameterValue ("glideon3");
            check (glideParam != nullptr && glideParam->load() < 0.5f, "glide 4 starts off");
            knob3->onToggle();
            check (glideParam != nullptr && glideParam->load() > 0.5f, "toggle turns glide 4 on");
            knob3->onToggle();
            check (glideParam != nullptr && glideParam->load() < 0.5f, "toggle turns glide 4 off");
        }

        // 4. Step value round-trips through the parameter (+7 semitones).
        if (auto* stepParam = processor.apvts.getParameter ("step5"))
        {
            stepParam->setValueNotifyingHost ((7.0f + 12.0f) / 24.0f);
            check (std::fabs (processor.getStepSemitones (5) - 7.0f) < 0.01f,
                   "step 6 reads back +7 semitones");
        }
        else
        {
            check (false, "step 6 parameter found");
        }

        // 5. Glide knob mouse path (diagnostic): a real drag must
        // change the time, and a real click must flip glide on/off.
        // These drive the knob through mouseDown/mouseDrag/mouseUp
        // exactly like Studio One does.
        if (knob3 != nullptr)
        {
            auto mouseSource = juce::Desktop::getInstance().getMainMouseSource();
            auto* timeParam3 = processor.apvts.getRawParameterValue ("glidetime3");
            auto* glideParam3 = processor.apvts.getRawParameterValue ("glideon3");
            const float timeBefore = timeParam3 != nullptr ? timeParam3->load() : -1.0f;
            const juce::Point<float> downPos (11.0f, 17.0f);
            const auto now = juce::Time::getCurrentTime();
            juce::MouseEvent down (mouseSource, downPos, juce::ModifierKeys(),
                                   0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                   knob3, knob3, now, downPos, now, 1, false);
            knob3->mouseDown (down);
            const juce::Point<float> dragPos (11.0f, 17.0f - 40.0f);
            juce::MouseEvent drag (mouseSource, dragPos, juce::ModifierKeys(),
                                   0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                   knob3, knob3, now, downPos, now, 1, true);
            knob3->mouseDrag (drag);
            knob3->mouseUp (drag);
            const float timeAfter = timeParam3 != nullptr ? timeParam3->load() : -1.0f;
            std::printf ("  glide knob drag: time %.0f -> %.0f, glide on %s\n",
                         timeBefore, timeAfter,
                         glideParam3 != nullptr && glideParam3->load() > 0.5f ? "yes" : "no");
            check (timeAfter != timeBefore, "glide knob: drag changes the time");
            // v2 fix: the drag itself turns glide on, so the knob does
            // something audible without a separate click.
            check (glideParam3 != nullptr && glideParam3->load() > 0.5f,
                   "glide knob: drag turns glide on");
            // Click (no move) on the same knob: glide flips back off.
            const auto now2 = juce::Time::getCurrentTime();
            juce::MouseEvent down2 (mouseSource, downPos, juce::ModifierKeys(),
                                    0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                    knob3, knob3, now2, downPos, now2, 1, false);
            knob3->mouseDown (down2);
            knob3->mouseUp (down2);
            check (glideParam3 != nullptr && glideParam3->load() < 0.5f,
                   "glide knob: click turns glide off");
        }
        else
        {
            check (false, "glide knob: knob 4 found for mouse test");
        }

        // 5. v2 sticky snap values (direct calls to the drag helper).
        check (snapSemitones (4.3f) == 5.0f, "snap 4.3 -> +5");
        check (snapSemitones (4.6f) == 5.0f, "snap 4.6 -> +5");
        check (snapSemitones (3.4f) == 3.0f, "snap 3.4 -> +3");
        check (snapSemitones (0.7f) == 0.0f, "snap 0.7 -> 0");
        check (snapSemitones (-0.7f) == 0.0f, "snap -0.7 -> 0");
        check (snapSemitones (-4.3f) == -5.0f, "snap -4.3 -> -5");
        check (snapSemitones (6.4f) == 7.0f, "snap 6.4 -> +7");
        check (snapSemitones (6.2f) == 6.0f, "snap 6.2 -> +6");
        check (snapSemitones (11.4f) == 12.0f, "snap 11.4 -> +12");
        check (snapSemitones (11.2f) == 11.0f, "snap 11.2 -> +11");
        check (snapSemitones (-11.4f) == -12.0f, "snap -11.4 -> -12");
        check (snapSemitones (2.0f) == 2.0f, "snap 2.0 -> +2");

        // 6. v2 grid backgrounds: render the editor and count the
        // column colours inside the grid rect (20,58,380,220).
        {
            juce::Image shot = editor->createComponentSnapshot (
                editor->getLocalBounds(), true, 1.0f);
            auto countColour = [&] (juce::uint32 argb)
            {
                int n = 0;
                for (int y = 58; y < 278; ++y)
                    for (int x = 20; x < 400; ++x)
                        if (shot.getPixelAt (x, y).getARGB() == argb)
                            ++n;
                return n;
            };
            const int altBg = countColour (0xff1e1e1e);
            // Dividers sit at fractional x (colW 23.75), so most of
            // their pixels are blends, not the exact divider colour.
            // Count grey pixels in the divider brightness band instead.
            int dividers = 0;
            for (int y = 58; y < 278; ++y)
            {
                if (y >= 166 && y <= 170)
                    continue; // centre line
                for (int x = 20; x < 400; ++x)
                {
                    const auto c = shot.getPixelAt (x, y);
                    const int r = c.getRed();
                    if (r == c.getGreen() && r == c.getBlue() && r >= 0x20 && r <= 0x2c)
                        ++dividers;
                }
            }
            const int dots = countColour (ShiftLookAndFeel::kAccent);
            std::printf ("  grid colours: alt-bg %d, dividers %d, zero dots %d\n",
                         altBg, dividers, dots);
            check (altBg > 5000, "grid: alternating column backgrounds draw");
            check (dividers > 1000, "grid: column dividers draw");
            check (dots > 100, "grid: zero steps show a dot on the centre line");

            // Hover: light column 5 and prove the render changes there.
            PitchGrid* grid = nullptr;
            for (auto* c : editor->getChildren())
                if (auto* g = dynamic_cast<PitchGrid*> (c))
                    grid = g;
            check (grid != nullptr, "grid: PitchGrid found");
            if (grid != nullptr)
            {
                grid->setHoverColumn (5);
                check (grid->getHoverColumn() == 5, "grid: hover column sets");
                juce::Image shot2 = editor->createComponentSnapshot (
                    editor->getLocalBounds(), true, 1.0f);
                int changed = 0, border = 0;
                const int x0 = 20 + (int) std::round (5.0f * 380.0f / 16.0f);
                const int x1 = 20 + (int) std::round (6.0f * 380.0f / 16.0f);
                for (int y = 58; y < 278; ++y)
                    for (int x = x0; x < x1; ++x)
                    {
                        if (shot.getPixelAt (x, y) != shot2.getPixelAt (x, y))
                            ++changed;
                        // Border edges sit at fractional x, so they
                        // blend; count the border brightness band.
                        const auto c = shot2.getPixelAt (x, y);
                        const int r = c.getRed();
                        if (r == c.getGreen() && r == c.getBlue() && r >= 0x50 && r <= 0x70)
                            ++border;
                    }
                std::printf ("  grid hover: changed %d px, border %d px\n", changed, border);
                check (changed > 1000, "grid: hover column lights up");
                check (border > 100, "grid: hover column border draws");
                grid->setHoverColumn (-1);
            }
        }

        // 7. v2 tape stop: buttons flip their parameter, the knob
        // sets the time, and the DSP halts the tape on a stop step.
        {
            juce::TextButton* tapeButton3 = nullptr;
            int tapeIndex = 0;
            for (auto* c : editor->getChildren())
            {
                if (auto* b = dynamic_cast<juce::TextButton*> (c))
                {
                    // Tape buttons are the 16 unnamed buttons; SEQ /
                    // RATE / STEPS carry text, tape buttons do not.
                    if (b->getButtonText().isEmpty())
                    {
                        if (tapeIndex == 3)
                            tapeButton3 = b;
                        ++tapeIndex;
                    }
                }
            }
            check (tapeIndex == 16, "tape: 16 stop buttons present");
            auto* tapeParam3 = processor.apvts.getRawParameterValue ("tapestop3");
            check (tapeParam3 != nullptr && tapeParam3->load() < 0.5f,
                   "tape: step 4 starts off");
            if (tapeButton3 != nullptr && tapeParam3 != nullptr)
            {
                // A real press runs setToggleState (flip) which
                // sends the click message synchronously; exercise
                // that exact call (triggerClick is async here).
                tapeButton3->setToggleState (true, juce::sendNotification);
                check (tapeParam3->load() > 0.5f, "tape: button press turns the stop on");
                check (tapeButton3->getToggleState(), "tape: button lights on");
                tapeButton3->setToggleState (false, juce::sendNotification);
                check (tapeParam3->load() < 0.5f, "tape: button press turns the stop off");
            }
            else
            {
                check (false, "tape: step 4 button found");
            }
            // Time knobs: both range 50-1500 ms, so tell them apart
            // by name (v3 adds the Start Time knob next to Stop Time).
            juce::Slider* stopKnob = nullptr;
            juce::Slider* startKnob = nullptr;
            for (auto* c : editor->getChildren())
            {
                if (auto* sl = dynamic_cast<juce::Slider*> (c))
                {
                    if (sl->getName() == "TapeStop")
                        stopKnob = sl;
                    else if (sl->getName() == "TapeStart")
                        startKnob = sl;
                }
            }
            check (stopKnob != nullptr, "tape: stop time knob present");
            check (startKnob != nullptr, "tape: start time knob present");
            if (stopKnob != nullptr)
            {
                stopKnob->setValue (800.0, juce::sendNotificationSync);
                check (std::fabs (processor.getTapeTimeMs() - 800.0f) < 1.0f,
                       "tape: stop knob sets the time to 800 ms");
            }
            if (startKnob != nullptr)
            {
                check (std::fabs (processor.getTapeStartMs() - 300.0f) < 1.0f,
                       "tape: start knob defaults to 300 ms");
                startKnob->setValue (600.0, juce::sendNotificationSync);
                check (std::fabs (processor.getTapeStartMs() - 600.0f) < 1.0f,
                       "tape: start knob sets the time to 600 ms");
                startKnob->setValue (10.0, juce::sendNotificationSync);
                check (std::fabs (processor.getTapeStartMs() - 50.0f) < 1.0f,
                       "tape: start knob clamps to 50 ms");
                startKnob->setValue (2000.0, juce::sendNotificationSync);
                check (std::fabs (processor.getTapeStartMs() - 1500.0f) < 1.0f,
                       "tape: start knob clamps to 1500 ms");
                // Back to defaults, so the proof shots show 300 ms.
                startKnob->setValue (300.0, juce::sendNotificationSync);
            }
            if (stopKnob != nullptr)
                stopKnob->setValue (300.0, juce::sendNotificationSync);
        }
        {
            // DSP: step 1 stops the tape for 300 ms. Feed a 440 Hz
            // sine at 120 BPM fallback, RATE 1/4 (step = 500 ms).
            ShiftProcessor tp;
            tp.prepareToPlay (44100.0, 512);
            // RATE 1/4: each step is 1 beat (500 ms at 120 BPM), so
            // the 300 ms halt fits inside step 1.
            if (auto* p = tp.apvts.getParameter ("stepvalue"))
                p->setValueNotifyingHost (0.0f);
            if (auto* p = tp.apvts.getParameter ("tapestop0"))
                p->setValueNotifyingHost (1.0f);
            if (auto* p = tp.apvts.getParameter ("tapetime"))
                p->setValueNotifyingHost ((300.0f - 50.0f) / 1450.0f);
            // v3: the restart now runs over the Start Time, so set it
            // to the 50 ms minimum — the resumed window (0.60-0.70 s)
            // below assumes the tape is back at full speed by then.
            if (auto* p = tp.apvts.getParameter ("tapestart"))
                p->setValueNotifyingHost (0.0f);
            check (tp.getTapeStop (0) && std::fabs (tp.getTapeTimeMs() - 300.0f) < 1.0f,
                   "tape: stop step + time read back");
            auto rmsIn = [&] (const juce::AudioBuffer<float>& b, int from, int to)
            {
                double sum = 0.0;
                for (int i = from; i < to; ++i)
                    sum += (double) b.getSample (0, i) * b.getSample (0, i);
                return std::sqrt (sum / juce::jmax (1, to - from));
            };
            auto freqIn = [&] (const juce::AudioBuffer<float>& b, int from, int to)
            {
                int crossings = 0;
                for (int i = from + 1; i < to; ++i)
                    if ((b.getSample (0, i) >= 0.0f) != (b.getSample (0, i - 1) >= 0.0f))
                        ++crossings;
                return (float) (crossings / (2.0 * (to - from) / 44100.0));
            };
            juce::AudioBuffer<float> out (2, 44100 * 2);
            out.clear();
            juce::MidiBuffer midi;
            double phase = 0.0;
            for (int block = 0; block < (44100 * 2) / 512; ++block)
            {
                juce::AudioBuffer<float> buf (2, 512);
                for (int i = 0; i < 512; ++i)
                {
                    const float v = 0.5f * std::sin ((float) phase);
                    phase += 2.0 * 3.141592653589793 * 440.0 / 44100.0;
                    buf.setSample (0, i, v);
                    buf.setSample (1, i, v);
                }
                tp.processBlock (buf, midi);
                const int at = block * 512;
                for (int ch = 0; ch < 2; ++ch)
                    out.copyFrom (ch, at, buf, ch, 0, 512);
            }
            const double early = rmsIn (out, (int) (0.05 * 44100), (int) (0.15 * 44100));
            const double stopped = rmsIn (out, (int) (0.40 * 44100), (int) (0.50 * 44100));
            const double resumed = rmsIn (out, (int) (0.60 * 44100), (int) (0.70 * 44100));
            const float earlyFreq = freqIn (out, (int) (0.05 * 44100), (int) (0.15 * 44100));
            const float resumedFreq = freqIn (out, (int) (0.60 * 44100), (int) (0.70 * 44100));
            std::printf ("  tape DSP: early rms %.3f (%.0f Hz), stopped rms %.3f, resumed rms %.3f (%.0f Hz)\n",
                         early, earlyFreq, stopped, resumed, resumedFreq);
            check (early > 0.05, "tape: sound plays at the start of the stop step");
            check (earlyFreq < 380.0f, "tape: pitch falls while the tape halts");
            check (stopped < 0.01, "tape: output is silent once halted");
            check (resumed > 0.05, "tape: sound returns on the next step");
            check (resumedFreq > 400.0f && resumedFreq < 480.0f,
                   "tape: pitch is back at 440 Hz on the next step");
        }

        // 9. v3 STEPS: 8 steps shows 8 glide knobs + 8 tape buttons,
        // spaced across the full width; 16 steps restores all 16.
        // The editor relays out on its 30 ms timer, so run one tick
        // after flipping the parameter, then count what is visible
        // and save the proof shot at each step count.
        {
            auto countVisible = [&] (bool countKnobs)
            {
                int n = 0;
                for (auto* c : editor->getChildren())
                {
                    if (countKnobs)
                    {
                        if (auto* k = dynamic_cast<GlideKnob*> (c))
                            if (k->isVisible())
                                ++n;
                    }
                    else if (auto* b = dynamic_cast<juce::TextButton*> (c))
                    {
                        if (b->getButtonText().isEmpty() && b->isVisible())
                            ++n;
                    }
                }
                return n;
            };
            auto countVisibleButtons = [&]
            {
                int n = 0;
                for (auto* c : editor->getChildren())
                    if (auto* b = dynamic_cast<juce::TextButton*> (c))
                        if (b->isVisible())
                            ++n;
                return n;
            };
            auto knobX = [&] (int index)
            {
                int i = 0;
                for (auto* c : editor->getChildren())
                    if (auto* k = dynamic_cast<GlideKnob*> (c))
                    {
                        if (i == index)
                            return k->getX();
                        ++i;
                    }
                return -1;
            };

            if (auto* p = processor.apvts.getParameter ("stepcount"))
                p->setValueNotifyingHost (0.0f); // 8 steps
            if (auto* ed = dynamic_cast<ShiftEditor*> (editor.get()))
                ed->runTimerTickForTest();
            check (processor.getStepCount() == 8, "steps: parameter reads 8");
            check (countVisible (true) == 8, "steps: 8 glide knobs visible at 8 steps");
            check (countVisible (false) == 8, "steps: 8 tape buttons visible at 8 steps");
            check (countVisibleButtons() == 15, "steps: 15 buttons visible at 8 steps");
            // Column 8 is ~47.5 px wide: knob 8 sits past x=300.
            check (knobX (7) > 300, "steps: knob 8 spreads out at 8 steps");
            saveSnapshot (editor.get(), args[0]);

            if (auto* p = processor.apvts.getParameter ("stepcount"))
                p->setValueNotifyingHost (1.0f); // 16 steps
            if (auto* ed = dynamic_cast<ShiftEditor*> (editor.get()))
                ed->runTimerTickForTest();
            check (processor.getStepCount() == 16, "steps: parameter reads 16");
            check (countVisible (true) == 16, "steps: 16 glide knobs visible at 16 steps");
            check (countVisible (false) == 16, "steps: 16 tape buttons visible at 16 steps");
            check (countVisibleButtons() == 23, "steps: 23 buttons visible at 16 steps");
            check (knobX (7) < 250, "steps: knob 8 packs back in at 16 steps");
            saveSnapshot (editor.get(), args[1]);
        }

        // 10. v3 tape stop/start: stop time 150 ms, start time 400 ms.
        // Step 0 (0-0.5 s) stops the tape, step 1 (0.5-1.0 s) restarts
        // it. The two ramps must each follow their own knob: silent
        // 100 ms after the 150 ms stop ramp proves the halt uses the
        // Stop Time, and a still-quiet restart 100-150 ms in proves
        // the restart uses the Start Time, not the stop time.
        {
            ShiftProcessor tp;
            tp.prepareToPlay (44100.0, 512);
            if (auto* p = tp.apvts.getParameter ("stepvalue"))
                p->setValueNotifyingHost (0.0f); // RATE 1/4: 500 ms per step
            if (auto* p = tp.apvts.getParameter ("tapestop0"))
                p->setValueNotifyingHost (1.0f);
            if (auto* p = tp.apvts.getParameter ("tapetime"))
                p->setValueNotifyingHost ((150.0f - 50.0f) / 1450.0f);
            if (auto* p = tp.apvts.getParameter ("tapestart"))
                p->setValueNotifyingHost ((400.0f - 50.0f) / 1450.0f);
            check (std::fabs (tp.getTapeTimeMs() - 150.0f) < 1.0f
                   && std::fabs (tp.getTapeStartMs() - 400.0f) < 1.0f,
                   "tape v3: stop 150 ms + start 400 ms read back");
            auto rmsIn = [&] (const juce::AudioBuffer<float>& b, int from, int to)
            {
                double sum = 0.0;
                for (int i = from; i < to; ++i)
                    sum += (double) b.getSample (0, i) * b.getSample (0, i);
                return std::sqrt (sum / juce::jmax (1, to - from));
            };
            auto freqIn = [&] (const juce::AudioBuffer<float>& b, int from, int to)
            {
                int crossings = 0;
                for (int i = from + 1; i < to; ++i)
                    if ((b.getSample (0, i) >= 0.0f) != (b.getSample (0, i - 1) >= 0.0f))
                        ++crossings;
                return (float) (crossings / (2.0 * (to - from) / 44100.0));
            };
            juce::AudioBuffer<float> out (2, 44100 * 2);
            out.clear();
            juce::MidiBuffer midi;
            double phase = 0.0;
            for (int block = 0; block < (44100 * 2) / 512; ++block)
            {
                juce::AudioBuffer<float> buf (2, 512);
                for (int i = 0; i < 512; ++i)
                {
                    const float v = 0.5f * std::sin ((float) phase);
                    phase += 2.0 * 3.141592653589793 * 440.0 / 44100.0;
                    buf.setSample (0, i, v);
                    buf.setSample (1, i, v);
                }
                tp.processBlock (buf, midi);
                const int at = block * 512;
                for (int ch = 0; ch < 2; ++ch)
                    out.copyFrom (ch, at, buf, ch, 0, 512);
            }
            const double early = rmsIn (out, (int) (0.02 * 44100), (int) (0.08 * 44100));
            const float earlyFreq = freqIn (out, (int) (0.02 * 44100), (int) (0.08 * 44100));
            const double stopped = rmsIn (out, (int) (0.25 * 44100), (int) (0.40 * 44100));
            const double restartEarly = rmsIn (out, (int) (0.60 * 44100), (int) (0.65 * 44100));
            const double restartMid = rmsIn (out, (int) (0.72 * 44100), (int) (0.77 * 44100));
            const double full = rmsIn (out, (int) (0.92 * 44100), (int) (0.98 * 44100));
            const float fullFreq = freqIn (out, (int) (0.92 * 44100), (int) (0.98 * 44100));
            std::printf ("  tape v3 DSP: early rms %.3f (%.0f Hz), stopped rms %.3f, "
                         "restart 0.60-0.65 s rms %.3f, 0.72-0.77 s rms %.3f, "
                         "full rms %.3f (%.0f Hz)\n",
                         early, earlyFreq, stopped, restartEarly, restartMid, full, fullFreq);
            check (early > 0.10, "tape v3: sound plays at the start of the stop step");
            check (earlyFreq < 380.0f, "tape v3: pitch falls while the tape halts");
            check (stopped < 0.01, "tape v3: silent 100 ms after the 150 ms stop ramp");
            check (restartEarly < 0.15, "tape v3: restart still quiet 100-150 ms in");
            check (restartMid > 0.15, "tape v3: restart past halfway at 220-270 ms in");
            check (full > 0.25, "tape v3: full volume back once the 400 ms restart ends");
            check (fullFreq > 400.0f && fullFreq < 480.0f,
                   "tape v3: pitch is back at 440 Hz after the restart");
        }

        std::printf ("UNIT TEST -> %s\n", ok ? "ALL PASS" : "FAILURES PRESENT");
        quit();
    }

    void shutdown() override {}
    void systemRequestedQuit() override { quit(); }
};

START_JUCE_APPLICATION (UnitTestApp)
