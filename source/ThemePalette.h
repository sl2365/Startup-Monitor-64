#pragma once
#include <JuceHeader.h>
#include <array>
#include <cstdint>

// The shared component-palette engine, with Afterglow-specific semantic roles.
// Keep these independent of APVTS, host state, the THEME blend and sequencer HSL.
namespace afterglowTheme
{
enum Role : std::size_t { background, panel, inset, border, text, value, track, knob,
    accent, indicator, controls, active, sync, power, bipolar, negative,
    headerFill, headerBorder, activeFill, menuBackground, menuHighlight,
    comboBackground, browserBackground, gridBackground, gateBackground, gridLine,
    targetRow, targetKnob, learnOutline, learnArmed, learnBadge, learnBadgeBorder,
    information, effectAccent, surroundTop, surroundBottom, mainPanelBackground,
    sequencerPanelBackground, effectTop, effectBottom, count };
struct RoleInfo { const char* key; const char* title; std::uint32_t factory; };
inline const std::array<RoleInfo, count> roles {{
    {"background", "Window background", 0xff1b2026},
    {"panel", "Theme editor panels", 0xff24292f},
    {"inset", "Theme editor inset / menus", 0xff171b20},
    {"border", "Theme editor outlines", 0xff41454c},
    {"text", "Control labels", 0xff8d949e},
    {"value", "Values / header text", juce::Colour(0xff8d949e).brighter(0.18f).getARGB()},
    {"track", "Knob tracks / panel outlines", 0xff343940},
    {"knob", "Knob bodies", 0xff2b3036},
    {"accent", "Header / preset accent", 0xff72b9a9},
    {"indicator", "Knob indicators / version", 0xffd2b84f},
    {"controls", "Sequencer controls / targets", 0xff65cbb9},
    {"active", "Radio / active LEDs", 0xffffad42},
    {"sync", "Sync indicators", 0xff55c96b},
    {"power", "Power indicator", 0xff82d16a},
    {"bipolar", "Bipolar indicator", 0xffd96b72},
    {"negative", "Negative polarity indicator", 0xff8f68cf},
    {"headerFill", "Button background", 0xff242a30},
    {"headerBorder", "Button / LED outlines", 0xff59616a},
    {"activeFill", "Active button background", 0xff47432c},
    {"menuBackground", "Menu / preset field background", 0xff14181d},
    {"menuHighlight", "Menu selection", 0xff2a3037},
    {"comboBackground", "Dropdown background", 0xff19151f},
    {"browserBackground", "Preset browser background", 0xff11151a},
    {"gridBackground", "Sequencer / target background", 0xff10151a},
    {"gateBackground", "Gate cell background", 0xff111820},
    {"gridLine", "Sequencer grid lines", 0xff3b4650},
    {"targetRow", "Inactive target row", 0xff171c21},
    {"targetKnob", "Target depth knob body", 0xff090c0f},
    {"learnOutline", "MIDI Learn outlines", 0xff69bfff},
    {"learnArmed", "MIDI Learn armed", 0xffffd46a},
    {"learnBadge", "MIDI Learn badge", 0xff316b9f},
    {"learnBadgeBorder", "MIDI Learn badge outline", 0xffa8d8ff},
    {"information", "Information strip / fallback logo", 0xffd3d3d3},
    {"effectAccent", "Mode accent / popup borders", 0xff1479b8},
    {"surroundTop", "Centre gradient top", 0xff24292f},
    {"surroundBottom", "Centre gradient bottom", 0xff24292f},
    {"mainPanelBackground", "Main control panel backgrounds", 0xff171b20},
    {"sequencerPanelBackground", "Sequencer panel backgrounds", 0xff171b20},
    {"effectTop", "Right gradient top / colour bar", 0xff1479b8},
    {"effectBottom", "Right gradient bottom", 0xff1479b8}
}};
using Palette = std::array<std::uint32_t, count>;
inline Palette factoryPalette() noexcept
{
    Palette p{};
    for (std::size_t i=0; i<count; ++i) p[i]=roles[i].factory;
    return p;
}
constexpr std::uint32_t opaque(std::uint32_t c) noexcept { return c | 0xff000000u; }
inline juce::Colour colour(const Palette& p, Role r) { return juce::Colour(p[r]); }

inline juce::Colour resolve(const Palette& p, Role r, juce::Colour factory)
{
    return p[r] == roles[r].factory ? factory : colour(p,r).withAlpha(factory.getAlpha());
}
inline juce::Colour mapColour(const Palette& p, juce::Colour factory)
{
    const auto rgb=opaque(factory.getARGB());
    for (std::size_t i=0; i<count; ++i)
        if (rgb==roles[i].factory) return resolve(p,static_cast<Role>(i),factory);
    switch(rgb)
    {
        case 0xff25292e: case 0xff555b63: return resolve(p,track,factory);
        case 0xff202328: case 0xff24282e: return resolve(p,knob,factory);
        case 0xff596069: case 0xff69717b: case 0xff41474e: return resolve(p,headerBorder,factory);
        case 0xff282c31: return resolve(p,headerFill,factory);
        case 0xffb5bac0: return resolve(p,value,factory);
        case 0xffff9363: return resolve(p,active,factory);
        case 0xff101419: return resolve(p,gridBackground,factory);
        case 0xff17201b: return resolve(p,inset,factory);
        default: return factory;
    }
}
struct PaletteProvider
{
    virtual ~PaletteProvider() = default;
    virtual const Palette& getThemePalette() const noexcept = 0;
};
inline const Palette& getPalette(const juce::LookAndFeel& look)
{
    if (const auto* provider=dynamic_cast<const PaletteProvider*>(&look)) return provider->getThemePalette();
    static const Palette defaults=factoryPalette();
    return defaults;
}
inline juce::Colour ink(const juce::LookAndFeel& look, juce::Colour factory)
{ return mapColour(getPalette(look),factory); }
inline juce::Colour ink(juce::Component& component, juce::Colour factory)
{ return ink(component.getLookAndFeel(),factory); }
inline juce::Colour ink(juce::TreeViewItem& item, juce::Colour factory)
{ if (auto* view=item.getOwnerView()) return ink(*view,factory); return factory; }

inline bool writeTheme(const juce::File& target,const Palette& palette)
{
    if (target.getParentDirectory().createDirectory().failed()) return false;
    juce::XmlElement xml("ComponentTheme");
    for(std::size_t i=0;i<count;++i) xml.setAttribute(roles[i].key,juce::Colour(palette[i]).toString());
    const juce::TemporaryFile temp(target);
    return temp.getFile().replaceWithText(xml.toString()) && temp.overwriteTargetFileWithTemporary();
}
inline bool readTheme(const juce::File& source,Palette& result)
{
    if(!source.existsAsFile() || source.getSize()>65536) return false;
    const auto xml=juce::XmlDocument::parse(source);
    if(!xml || !xml->hasTagName("ComponentTheme")) return false;
    auto next=factoryPalette();
    for(std::size_t i=0;i<count;++i)
    {
        const auto s=xml->getStringAttribute(roles[i].key);
        if(s.length()!=8 || !s.containsOnly("0123456789abcdefABCDEF")) return false;
        next[i]=opaque(juce::Colour::fromString(s).getARGB());
    }
    result=next; return true;
}
}
