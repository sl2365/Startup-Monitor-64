#pragma once

#include <JuceHeader.h>
#include <cmath>
#include <functional>

// Dusk v1.29.1 compactFilterRadio rendering, specialised for radio groups.
// Heading alignment is left rather than Dusk's centred ComboBox heading.
namespace dca::compactRadio
{
inline constexpr float diameter = 10.0f;
inline constexpr float centreX = 9.0f;
inline constexpr float headingFontSize = 10.5f;
inline constexpr float optionFontSize = 9.0f;
inline constexpr int headingHeight = 12;
inline constexpr int firstRowOffset = 14;
inline constexpr int rowHeight = 18;
inline constexpr int rowPitch = 20;
inline constexpr int headingInset = static_cast<int>(centreX - diameter * 0.5f);
inline juce::Colour textColour() { return juce::Colour(0xff8d949e); }

// Smaller solid sequencer status LEDs share this size with their hit test.
inline constexpr float smallSequencerDiameter = 8.0f;
inline float labelLedDiameter(const juce::ToggleButton& button)
{
    return static_cast<bool>(button.getProperties().getWithDefault("smallSequencerLed", false))
        ? smallSequencerDiameter : diameter;
}

// The layout cell may include empty space for alignment, but only the visible
// LED-to-text span is interactive. Keep that span independent of the glow.
class LedLabelToggle final : public juce::ToggleButton
{
public:
    explicit LedLabelToggle(const juce::String& text = {})
        : juce::ToggleButton(text)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    bool hitTest(int x, int y) override
    {
        if (!juce::ToggleButton::hitTest(x, y)) return false;
        const bool compact = static_cast<bool>(getProperties().getWithDefault("compactRadioToggle", false));
        const bool sequencer = static_cast<bool>(getProperties().getWithDefault("sequencerLabelStyle", false));
        const juce::Font font(compact ? juce::FontOptions(optionFontSize, juce::Font::bold)
            : sequencer ? juce::FontOptions(10.5f, juce::Font::bold) : juce::FontOptions(11.0f));
        const float textWidth = juce::GlyphArrangement::getStringWidth(font, getButtonText());
        const float fixedCentre = compact ? centreX : static_cast<float>(getProperties().getWithDefault("fixedLedCentreX", -1.0f));
        const float ledDiameter = compact ? diameter : labelLedDiameter(*this);
        const float left = fixedCentre >= 0.0f ? fixedCentre - ledDiameter * 0.5f
            : (static_cast<float>(getWidth()) - ledDiameter - 5.0f - textWidth) * 0.5f;
        const int textX = juce::roundToInt(left + ledDiameter + 5.0f);
        return x >= static_cast<int>(std::floor(left))
            && x < static_cast<int>(std::ceil(static_cast<float>(textX) + textWidth));
    }
};

inline void configureHeading(juce::Label& label)
{
    label.setBorderSize(juce::BorderSize<int>(0));
    label.setJustificationType(juce::Justification::centredLeft);
    label.setColour(juce::Label::textColourId, textColour());
    label.setFont(juce::Font(juce::FontOptions(headingFontSize, juce::Font::bold)));
    label.getProperties().set("compactRadioHeading", true);
}

inline void configure(juce::ToggleButton& button)
{
    button.getProperties().set("compactRadioToggle", true);
    button.getProperties().set("activeColour", juce::Colour(0xffffad42).toString());
    button.setColour(juce::ToggleButton::textColourId, textColour());
    button.setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

inline void draw(juce::Graphics& g, juce::ToggleButton& button,
                 bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown,
                 const std::function<juce::Colour(juce::Colour)>& resolve = {})
{
    const auto ink = [&resolve](juce::Colour c) { return resolve ? resolve(c) : c; };
    const auto bounds = button.getLocalBounds().toFloat();
    const bool active = button.getToggleState();
    const bool enabled = button.isEnabled();
    auto activeColour = juce::Colour(0xffffad42);
    const auto configuredColour = button.getProperties()
        .getWithDefault("activeColour", juce::var()).toString();
    if (configuredColour.isNotEmpty())
        activeColour = juce::Colour::fromString(configuredColour);

    activeColour = ink(activeColour);
    if (shouldDrawButtonAsHighlighted)
        activeColour = activeColour.brighter(0.10f);
    if (shouldDrawButtonAsDown)
        activeColour = activeColour.darker(0.15f);

    const juce::Font toggleFont(juce::FontOptions(optionFontSize, juce::Font::bold));
    const juce::Point<float> centre(centreX, bounds.getCentreY());
    const auto ledBounds = juce::Rectangle<float>(diameter, diameter).withCentre(centre);
    if (active && enabled)
    {
        g.setColour(activeColour.withAlpha(0.20f));
        g.fillEllipse(ledBounds.expanded(3.0f));
    }

    // Compact filter selectors use Transform's radio treatment: a dark
    // centre, grey/amber ring and a small amber dot for the selected item.
    g.setColour(ink(juce::Colour(0xff24282e)));
    g.fillEllipse(ledBounds);
    g.setColour(active ? activeColour.brighter(0.30f) : ink(juce::Colour(0xff596069)));
    g.drawEllipse(ledBounds, 1.0f);
    if (active)
    {
        g.setColour(activeColour);
        g.fillEllipse(ledBounds.reduced(2.5f));
    }

    g.setColour(button.isEnabled()
        ? button.findColour(juce::ToggleButton::textColourId)
        : ink(textColour()).darker(0.35f));
    g.setFont(toggleFont);
    const int textX = juce::roundToInt(centre.x + diameter * 0.5f + 5.0f);
    g.drawFittedText(button.getButtonText(), textX, 0,
                     juce::jmax(0, button.getWidth() - textX), button.getHeight(),
                     juce::Justification::centredLeft, 1);
}
}
